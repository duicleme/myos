/* Synchronous Gen9 linear XRGB blits. The private PPGTT contains only
 * the GOP scanout, one batch page, and contiguous PMM surface leases. */
#define BLT_COUNT 10u
#define BLT_BATCH (ARENA + 15u * 4096)
#define BLT_VA(i) (0x4000000u + (i) * 0x1000000u)
static Q pool[BLT_COUNT], tables[128];
static U ntables, pages2d, leases, allowed, generation, copyCount, fillCount, scrollCount;
static U benchOnly, displayCopies;

static Q newTable(void)
{
    if (ntables >= 128)
        return 0;
    Q p = AllocatePhysicalPage();
    if (!p)
        return 0;
    tables[ntables++] = p;
    if (p >= (1ULL << 39))
        return 0;
    memset((void *)p, 0, 4096);
    return p;
}

static int mapGpu(U va, Q pa, U pages)
{
    if (!pa || ((va | pa) & 4095) || pa + pages * 4096ULL > (1ULL << 39))
        return 0;
    for (U i = 0; i < pages; i++, va += 4096, pa += 4096) {
        Q *t = (Q *)rootPage;
        for (int shift = 39; shift > 12; shift -= 9) {
            U n = (U)(((Q)va >> shift) & 511);
            if (!t[n]) {
                Q page = newTable();
                if (!page)
                    return 0;
                t[n] = page | 3;
            }
            t = (Q *)(t[n] & ~4095ULL);
        }
        U idx = (va >> 12) & 511;
        if (t[idx])
            return 0;
        t[idx] = pa | 3;
    }
    return 1;
}

static int setupVm(void)
{
    Q base = cfgAt(0, 0, 0, 0xb0) & 0xfff00000u;

    pages2d = (U)(((Q)screen->width * screen->height * 4 + 4095) >> 12);
    if (!pages2d || pages2d > 3072 || screen->stride > 8191 ||
        !mapGpu(BLT_BATCH, base + BLT_BATCH, 1))
        return 0;
    if (!benchOnly && !mapGpu(0, base, (U)(((Q)screen->stride * screen->height * 4 + 4095) >> 12)))
        return 0;
    for (U i = 0; i < (benchOnly ? 2u : BLT_COUNT); i++) {
        pool[i] = AllocatePageRun(pages2d);
        if (!pool[i] || !mapGpu(BLT_VA(i), pool[i], pages2d))
            return 0;
        memset((void *)pool[i], 0, pages2d * 4096ULL);
    }
    _mm_mfence();
    return 1;
}

static void closeVm(void)
{
    while (ntables)
        FreePhysicalPage(tables[--ntables]);
    for (U i = 0; i < BLT_COUNT; i++) {
        /* Leased pages revert to ordinary SurfaceDrop ownership. */
        if (pool[i] && !(leases & (1u << i)))
            for (U j = 0; j < pages2d; j++)
                FreePhysicalPage(pool[i] + 4096ULL * j);
        pool[i] = 0;
    }
    leases = 0;
}

int GpuBltActive(void)
{
    return holding && allowed && !quarantine;
}

U GpuBltGeneration(void)
{
    return generation;
}

Q GpuBltLease(Q bytes)
{
    if (!GpuBltActive() || bytes != (Q)screen->width * screen->height * 4)
        return 0;
    for (U i = 0; i < BLT_COUNT - 1; i++)
        if (!(leases & (1u << i))) {
            leases |= 1u << i;
            memset((void *)pool[i], 0, pages2d * 4096ULL);
            return pool[i];
        }
    return 0;
}

int GpuBltDrop(Q ptr)
{
    for (U i = 0; i < BLT_COUNT; i++)
        if (ptr && pool[i] == ptr) {
            leases &= ~(1u << i);
            return 1;
        }
    return 0;
}

void GpuBltStop(void)
{
    allowed = 0;
    if (holding) {
        releaseEngine();
        status = quarantine ? "BCS PINNED - REBOOT" : "BLT OFF / CPU";
    }
}

static int region(const Framebuffer *f, int x, int y, int w, int h, U *base, U *xy)
{
    if (!f || !f->pixels || x < 0 || y < 0 || w <= 0 || h <= 0 || !f->stride || f->stride > 8191 ||
        (Q)x + w > f->width || (Q)y + h > f->height || f->width > f->stride)
        return 0;
    Q ptr = (Q)f->pixels, delta = 0;
    U rows = screen->height;
    if (f->pixels == screen->pixels && f->stride == screen->stride)
        *base = 0;
    else {
        U i = 0;
        for (; i < BLT_COUNT; i++)
            if (pool[i] && ptr >= pool[i] && ptr - pool[i] < pages2d * 4096ULL)
                break;
        if (i == BLT_COUNT || f->stride != screen->width || (ptr & 3))
            return 0;
        delta = (ptr - pool[i]) / 4;
        *base = BLT_VA(i);
    }
    U px = (U)(delta % f->stride) + (U)x, py = (U)(delta / f->stride) + (U)y;
    if (px + w > f->stride || py + h > rows || py + h > 32767)
        return 0;
    *xy = px | (py << 16);
    return 1;
}

static Q stamp(void);

typedef struct {
    Q total, submit, wait;
    U rp;
} Sample;

static Sample *probe;
static Sample report[2];
static Q baseline[2];
static U ready, patLo, patHi, patValid;

static int sendBlt(const U *batch, U len)
{
    if (!holding || issued == ~0u || len > 256)
        return 0;
    U seq = issued + 1, ringWords[20] = {0x18800101u, BLT_BATCH, 0, 0};
    U ctx2 = ARENA + 4096 * (7 + 4 * (seq & 1));
    static U state[171];
    memset(state, 0, sizeof state);
    contextImage(state, bring, 80);
    packet(ringWords + 4, bres, seq);
    if (!pollReg(&ENG(0x234), 0x6001cu, 0, 150000000ULL))
        return 0;
    if (!publish(cpuPtr(BLT_BATCH), batch, len) || !publish(cpuPtr(bring), ringWords, 20) ||
        !publish(cpuPtr(ctx2) + 1024, state, 171))
        return 0;
    _mm_mfence();
    issued = seq;
    ENG(0x230) = 0;
    ENG(0x230) = 0;
    ENG(0x230) = 2 + (seq & 1);
    ENG(0x230) = ctx2 | 0x11du;
    (void)ENG(0x234);
    Q posted = probe ? stamp() : 0;
    if (probe)
        probe->rp = ENG(0x101c);
    if (!fenceWait(cpuPtr(bres), seq))
        return 0;
    if (probe)
        probe->wait = stamp() - posted;
    completed++;
    return 1;
}

typedef struct {
    U words[256], n, copies, fills, display;
} BltList;

static U grouped, fillFast, copyFast, groupFast;

static int appendBlt(BltList *list, const Framebuffer *to, int x, int y, const Framebuffer *from,
                     int sx, int sy, int w, int h, U color)
{
    U dst, src = 0, xy, sxy = 0, cmd[12] = {0};
    if (!holding || !region(to, x, y, w, h, &dst, &xy))
        return 0;
    if (from && (!region(from, sx, sy, w, h, &src, &sxy) ))
        return 0;
    /* Compare physical surface coordinates, including client view offsets. */
    if (from && src == dst) {
        U ax = xy & 65535, ay = xy >> 16, bx = sxy & 65535, by = sxy >> 16;
        if (ax < bx + w && bx < ax + w && ay < by + h && by < ay + h)
            return 0;
    }
    cmd[0] = from ? 0x54f00008u : 0x54300005u;
    cmd[1] = (from ? 0x03cc0000u : 0x03f00000u) | to->stride * 4;
    cmd[2] = xy;
    cmd[3] = xy + (U)w + ((U)h << 16);
    cmd[4] = dst;
    if (from) {
        cmd[6] = sxy;
        cmd[7] = from->stride * 4;
        cmd[8] = src;
        cmd[10] = 0x05000000;
    } else {
        cmd[6] = color;
        cmd[7] = 0x05000000;
    }
    U count = from ? 10u : 7u;
    if (list->n + count > 254)
        return 0;
    for (U i = 0; i < count; i++)
        list->words[list->n++] = cmd[i];
    if (from) {
        list->copies++;
        if (!dst)
            list->display++;
    } else
        list->fills++;
    return 1;
}

static int flushBlt(BltList *list)
{
    if (!list->n)
        return 0;
    list->words[list->n++] = 0x05000000;
    if (list->n & 1) {
        list->words[list->n] = 0;
        list->n++;
    }
    if (!sendBlt(list->words, list->n)) {
        hangs++;
        GpuBltStop();
        status = quarantine ? "BLT PINNED - REBOOT" : "BLT TIMEOUT / CPU";
        return 0;
    }
    if (list->copies + list->fills > 1)
        grouped++;
    copyCount += list->copies;
    displayCopies += list->display;
    fillCount += list->fills;
    return 1;
}

static int blit(const Framebuffer *to, int x, int y, const Framebuffer *from, int sx, int sy, int w,
                int h, U color)
{
    BltList list;
    list.n = list.copies = list.fills = list.display = 0;
    return appendBlt(&list, to, x, y, from, sx, sy, w, h, color) && flushBlt(&list);
}

int GpuLayers(const Framebuffer *dst, const BltLayer *layers, int count)
{
    if (!GpuBltActive() || !groupFast || count < 2 || count > 8)
        return 0;
    BltList list;
    Q pixels = 0;
    list.n = list.copies = list.fills = list.display = 0;
    for (int i = 0; i < count; i++) {
        const BltLayer *l = layers + i;
        if (!l->src || !appendBlt(&list, dst, l->x, l->y, l->src, l->sx, l->sy, l->w, l->h, 0))
            return 0;
        pixels += (Q)l->w * l->h;
    }
    if (pixels < (Q)screen->width * screen->height)
        return 0;
    return flushBlt(&list);
}

int GpuBltFill(const Framebuffer *f, int x, int y, int w, int h, U color)
{
    return GpuBltActive() && fillFast && w > 0 && h > 0 && (Q)w * h >= 65536 &&
           blit(f, x, y, 0, 0, 0, w, h, color);
}

int GpuBltCopy(const Framebuffer *d, int x, int y, const Framebuffer *s, int sx, int sy, int w,
               int h)
{
    return GpuBltActive() && copyFast && s && w > 0 && h > 0 && (Q)w * h >= 32768 &&
           blit(d, x, y, s, sx, sy, w, h, 0);
}

int GpuTextCache(const Framebuffer *f, int x, int y, int w, int h, int cachedY, int save)
{
    if (!GpuBltActive() || !copyFast || w <= 0 || h <= 0 || (Q)w * h < 131072)
        return 0;
    Framebuffer cache = *screen;
    cache.pixels = (volatile U *)pool[BLT_COUNT - 1];
    cache.stride = screen->width;
    if (save)
        return blit(&cache, 0, cachedY, f, x, y, w, h, 0);
    if (!blit(f, x, y, &cache, 0, cachedY, w, h, 0))
        return 0;
    scrollCount++;
    return 1;
}

static void stats2d(GpuLog log)
{
    log(GpuBltActive() ? "BLT ON" : "BLT OFF");
    number(log, "BLT GROUPS ", grouped, 0);
    number(log, "BLT FILLS ", fillCount, 0);
    number(log, "BLT COPIES ", copyCount, 0);
    number(log, "BLT DISPLAY COPIES ", displayCopies, 0);
    number(log, "BLT TEXT REUSES ", scrollCount, 0);
    number(log, "BLT SURFACE MASK HEX ", leases, 1);
    bcsStatus(log);
}

static Q stamp(void)
{
    _mm_mfence();
    _mm_lfence();
    Q t = __rdtsc();
    _mm_lfence();
    return t;
}

static Q median(Q *v)
{
    Q a = v[0], b = v[1], c = v[2];
    if (a > b) {
        Q tmp = a;
        a = b;
        b = tmp;
    }
    return c < a ? a : c > b ? b : c;
}

static int trial(Framebuffer *a, Framebuffer *b, U kind, Q *elapsed)
{
    U n = a->width * a->height;
    int w = (int)a->width, h = (int)a->height;
    BltList list;
    list.n = list.copies = list.fills = list.display = 0;
    b->pixels[0] = 0;
    Q start = stamp();
    for (U j = 0; j < 8; j++) {
        U color = 0xff112200u + j;
        if (kind == 3) {
            U i = 0;
            __m128i v = _mm_set1_epi32((int)color);
            for (; i + 4 <= n; i += 4)
                _mm_storeu_si128((__m128i *)(b->pixels + i), v);
            for (; i < n; i++)
                b->pixels[i] = color;
            _mm_mfence();
            for (i = 0; i + 4 <= n; i += 4)
                _mm_storeu_si128((__m128i *)(b->pixels + i),
                                 _mm_loadu_si128((const __m128i *)(a->pixels + i)));
            for (; i < n; i++)
                b->pixels[i] = a->pixels[i];
            _mm_mfence();
        } else if (kind == 0) {
            for (U i = 0; i < n; i++)
                b->pixels[i] = color;
            _mm_mfence();
            for (U i = 0; i < n; i++)
                b->pixels[i] = a->pixels[i];
            _mm_mfence();
        } else if (kind == 1) {
            if (!blit(b, 0, 0, 0, 0, 0, w, h, color) || !blit(b, 0, 0, a, 0, 0, w, h, 0))
                return 0;
        } else if (!appendBlt(&list, b, 0, 0, 0, 0, 0, w, h, color) ||
                   !appendBlt(&list, b, 0, 0, a, 0, 0, w, h, 0))
            return 0;
    }
    if (kind == 2 && !flushBlt(&list))
        return 0;
    *elapsed = stamp() - start;
    for (U i = 0; i < n; i++)
        if (b->pixels[i] != (i ^ 0x55aa55aau))
            return 0;
    return 1;
}

/* One screen split into four disjoint regions for desktop dispatch. */
static int layerTrial(Framebuffer *a, Framebuffer *b, int useGpu, Q *ticks)
{
    U n = a->width * a->height;
    for (U i = 0; i < n; i++)
        b->pixels[i] = 0;
    BltList list;
    list.n = list.copies = list.fills = list.display = 0;
    Q start = stamp();
    for (U k = 0; k < 4; k++) {
        U y = k * a->height / 4, end = (k + 1) * a->height / 4;
        if (useGpu) {
            if (!appendBlt(&list, b, 0, (int)y, a, 0, (int)y, (int)a->width, (int)(end - y), 0))
                return 0;
        } else {
            U i = y * a->width, last = end * a->width;
            for (; i + 4 <= last; i += 4)
                _mm_storeu_si128((__m128i *)(b->pixels + i),
                                 _mm_loadu_si128((const __m128i *)(a->pixels + i)));
            for (; i < last; i++)
                b->pixels[i] = a->pixels[i];
        }
    }
    if (useGpu && !flushBlt(&list))
        return 0;
    *ticks = stamp() - start;
    for (U i = 0; i < n; i++)
        if (b->pixels[i] != (i ^ 0x55aa55aau))
            return 0;
    return 1;
}

/* Sample a full surface. Keep the phase times from the median GPU run. */
static int calibrate(Framebuffer *a, Framebuffer *b, U copy)
{
    U n = a->width * a->height;
    Q cpu[3], gpu[3];
    Sample runs[3] = {0};
    const U color = 0xff449988u;
    for (U r = 0; r < 3; r++)
        for (U j = 0; j < 2; j++) {
            for (U i = 0; i < n; i++)
                b->pixels[i] = 0;
            if ((j + r) & 1) {
                probe = &runs[r];
                Q start = stamp();
                int ok = blit(b, 0, 0, copy ? a : 0, 0, 0, (int)a->width, (int)a->height, color);
                gpu[r] = stamp() - start;
                probe = 0;
                if (!ok)
                    return 0;
                runs[r].total = gpu[r];
                runs[r].submit = gpu[r] - runs[r].wait;
            } else {
                Q start = stamp();
                U i = 0;
                __m128i v = _mm_set1_epi32((int)color);
                for (; i + 4 <= n; i += 4) {
                    if (copy)
                        v = _mm_loadu_si128((const __m128i *)(a->pixels + i));
                    _mm_storeu_si128((__m128i *)(b->pixels + i), v);
                }
                for (; i < n; i++)
                    b->pixels[i] = copy ? a->pixels[i] : color;
                cpu[r] = stamp() - start;
            }
            for (U i = 0; i < n; i++)
                if (b->pixels[i] != (copy ? (i ^ 0x55aa55aau) : color))
                    return 0;
        }
    baseline[copy] = median(cpu);
    for (U i = 0; i < 3; i++)
        if (gpu[i] == median(gpu)) {
            report[copy] = runs[i];
            break;
        }
    return 1;
}

static int faster(Q g, Q c)
{
    return c && g && g < c - c / 10;
}

static void profileLog(GpuLog log)
{
    if (!ready) {
        log("RUN GPUBENCH FIRST");
        return;
    }
    log("35-13-2 LAST CALIBRATION / TSC");
    if (patValid) {
        number(log, "PRIVATE PAT LO HEX ", patLo, 1);
        number(log, "PRIVATE PAT HI HEX ", patHi, 1);
    } else
        log("PRIVATE PAT UNAVAILABLE");
    for (U k = 0; k < 2; k++) {
        Sample *v = &report[k];
        log(k ? "COPY" : "FILL");
        number(log, "CPU SSE2 ", baseline[k], 0);
        number(log, "BLT TOTAL ", v->total, 0);
        number(log, "HOST OUTSIDE WAIT ", v->submit, 0);
        number(log, "FENCE + IDLE WAIT ", v->wait, 0);
        if (v->rp != ~0u)
            number(log, "GT CAGF CODE ", v->rp >> 23, 0);
        else
            log("GT STATUS UNAVAILABLE");
    }
}

static void benchBlt(GpuLog log, int keep)
{
    if (holding || enabled || stuck || quarantine || planeMem) {
        log("GPUOFF REQUIRED OR REBOOT IF PINNED");
        return;
    }
    ready = 0;
    request2d = 1;
    benchOnly = !keep;
    runBcs(log);
    request2d = benchOnly = 0;
    if (!holding) {
        log("BLT START FAILED");
        return;
    }
    Framebuffer a = *screen, b = *screen;
    a.stride = b.stride = screen->width;
    a.pixels = (volatile U *)pool[0];
    b.pixels = (volatile U *)pool[1];
    U n = a.width * a.height;
    if (a.width < 64 || a.height < 64)
        goto failed;
    for (U i = 0; i < n; i++) {
        a.pixels[i] = i ^ 0x55aa55aa;
        b.pixels[i] = 0;
    }
    _mm_mfence();
    if (!blit(&b, 3, 5, 0, 0, 0, 37, 19, 0xff314159))
        goto failed;
    for (U i = 0; i < n; i++) {
        U x = i % a.width, y = i / a.width;
        if (b.pixels[i] != ((x >= 3 && x < 40 && y >= 5 && y < 24) ? 0xff314159u : 0)) {
            log("BLT FILL MISMATCH");
            goto failed;
        }
    }
    log("BLT FILL PASS");
    if (!blit(&b, 2, 4, &a, 7, 8, 44, 22, 0))
        goto failed;
    for (U i = 0; i < n; i++) {
        U x = i % a.width, y = i / a.width;
        if (b.pixels[i] !=
            ((x >= 2 && x < 46 && y >= 4 && y < 26) ? ((i + 4 * a.width + 5) ^ 0x55aa55aau) : 0)) {
            log("BLT COPY MISMATCH");
            goto failed;
        }
    }
    log("BLT COPY PASS");
    {
        BltList check;
        check.n = check.copies = check.fills = check.display = 0;
        if (!appendBlt(&check, &b, 0, 0, 0, 0, 0, 64, 64, 0x12345678) ||
            !appendBlt(&check, &b, 4, 6, &a, 2, 3, 36, 28, 0) ||
            !appendBlt(&check, &b, 9, 8, 0, 0, 0, 10, 10, 0x22223333) || !flushBlt(&check))
            goto failed;
        for (U y = 0; y < 64; y++)
            for (U x = 0; x < 64; x++) {
                U expected = 0x12345678;
                if (x >= 4 && x < 40 && y >= 6 && y < 34)
                    expected = ((y - 3) * a.width + x - 2) ^ 0x55aa55aau;
                if (x >= 9 && x < 19 && y >= 8 && y < 18)
                    expected = 0x22223333;
                if (b.pixels[y * a.width + x] != expected) {
                    log("BATCH ORDER FAIL");
                    goto failed;
                }
            }
        log("BATCH ORDER PASS");
        patValid = 0;
        if (mapRegion(FLUSH_VA, mmio + 0x4000, 1)) {
            patLo = *(volatile U *)(FLUSH_VA + 0xe0);
            patHi = *(volatile U *)(FLUSH_VA + 0xe4);
            patValid = patLo != ~0u || patHi != ~0u;
            UnmapPage(FLUSH_VA);
        }
        if (!keep) {
            Q times[4][3];
            for (U r = 0; r < 3; r++)
                for (U j = 0; j < 4; j++) {
                    U k = (r + j) % 4;
                    if (!trial(&a, &b, k, &times[k][r]))
                        goto failed;
                }
            Q cpu = median(times[0]), single = median(times[1]), batch = median(times[2]);
            number(log, "CPU TSC ", cpu, 0);
            number(log, "BLT SINGLE TSC ", single, 0);
            number(log, "BLT BATCH TSC ", batch, 0);
            Q simd = median(times[3]);
            number(log, "CPU SSE2 TSC ", simd, 0);
        }
        if (!calibrate(&a, &b, 0) || !calibrate(&a, &b, 1))
            goto failed;
        fillFast = faster(report[0].total, baseline[0]);
        copyFast = faster(report[1].total, baseline[1]);
        Q ct[3], gt[3];
        for (U t = 0; t < 3; t++) {
            if (!layerTrial(&a, &b, 0, &ct[t]) || !layerTrial(&a, &b, 1, &gt[t]))
                goto failed;
        }
        Q layerCpu = median(ct), layerGpu = median(gt);
        number(log, "LAYER CPU TSC ", layerCpu, 0);
        number(log, "LAYER GPU TSC ", layerGpu, 0);
        groupFast = layerGpu < layerCpu - layerCpu / 10;
        ready = 1;
        log(fillFast ? "FILL GPU" : "FILL CPU");
        log(copyFast ? "COPY GPU" : "COPY CPU");
        log(groupFast ? "BATCH GPU" : "BATCH CPU");
    }
    if (keep && !fillFast && !copyFast && !groupFast) {
        GpuBltStop();
        log(quarantine ? "BCS PINNED - REBOOT" : "AUTO CPU - START X");
        return;
    }
    if (keep) {
        allowed = 1;
        generation++;
        status = "35-13-2 BLT ON / GOP";
        grouped = copyCount = fillCount = scrollCount = displayCopies = 0;
        log("BLT ON - START X");
    } else {
        GpuBltStop();
        log(quarantine ? "BCS PINNED - REBOOT" : "BLT BENCH PASS");
        if (!quarantine)
            log("BLTPROF FOR TIMES / BLTON FOR AUTO");
    }
    return;
failed:
    GpuBltStop();
    log("BLT FAILED / CPU");
    stats2d(log);
}

static int bltCommand(const char *line, GpuLog log)
{
    if (eq(line, "GPUHELP")) {
        log("MYOS 35-13-2 / BEFORE X");
        log("GPUOFF THEN GPUSTOLEN - REQUIRE DSM PASS");
        log("GPUBENCH - TEST CPU AND GPU DIRECTLY");
        log("BLTPROF - LAST TIMINGS");
        log("BLTON - AUTO SELECT THEN START X");
        log("AUTO CPU - GPU SLOWER OR BELOW MARGIN");
        log("BLTSTAT - STATUS / BLTOFF - STOP");
    } else if (eq(line, "BLTPROF"))
        profileLog(log);
    else if (eq(line, "GPUBENCH"))
        benchBlt(log, 0);
    else if (eq(line, "BLTON"))
        benchBlt(log, 1);
    else if (eq(line, "BLTOFF")) {
        GpuBltStop();
        stats2d(log);
    } else if (eq(line, "BLTSTAT"))
        stats2d(log);
    else
        return 0;
    return 1;
}
