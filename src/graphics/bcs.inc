/* Coffee Lake BCS0. Single BSP caller, synchronous submissions only.
 * Allocate GGTT offsets inside a verified existing DSM mapping. */
#define BCS_BASE 0x22000u
#define ARENA 0x01000000u
#define ENGINE_VA (IO + 0x20000ULL)
static U usedPages, extent[16], issued, completed, hangs, resets, quarantine;
static Q rootPage;

static U takePages(U n)
{
    if (!n || n > 16)
        return 0;
    for (U i = 0; i + n <= 16; i++) {
        U mask = ((1u << n) - 1) << i;
        if (!(usedPages & mask)) {
            usedPages |= mask;
            extent[i] = n;
            return ARENA + i * 4096;
        }
    }
    return 0;
}

static int givePages(U addr)
{
    U i = (addr - ARENA) >> 12;
    if (quarantine || i >= 16 || (addr & 4095) || !extent[i])
        return 0;
    usedPages &= ~(((1u << extent[i]) - 1) << i);
    extent[i] = 0;
    return 1;
}

static volatile U *cpuPtr(U g)
{
    return (volatile U *)(planeMem + (g - ARENA));
}

static void lri(volatile U *p, const U *offsets, U count, U engine)
{
    *p++ = 0x11001000u | (count * 2 - 1);
    for (U i = 0; i < count; i++) {
        *p++ = engine + offsets[i];
        *p++ = 0;
    }
}

/* Register state on the second page of the Gen9 non-render context. */
static void engineContext(volatile U *r, U ring, U tail, U engine)
{
    static const U a[] = {0x244, 0x34,  0x30,  0x38,  0x3c,  0x168, 0x140,
                          0x110, 0x11c, 0x114, 0x118, 0x1c0, 0x1c4, 0x1c8};
    static const U b[] = {0x3a8, 0x28c, 0x288, 0x284, 0x280, 0x27c, 0x278, 0x274, 0x270};
    static const U c[] = {0x200};
    U d[44] = {0x28, 0x9c, 0xc0, 0x178, 0x17c, 0x358, 0x170, 0x150, 0x154, 0x158, 0x41c};
    for (U i = 0; i < 32; i++)
        d[11 + i] = 0x600 + 4 * i;
    d[43] = 0x68;
    lri(r + 1, a, 14, engine);
    lri(r + 33, b, 9, engine);
    lri(r + 65, c, 1, engine);
    lri(r + 81, d, 44, engine);
    r[170] = 0x05000000;
    r[3] = 0x00090009; /* inhibit initial restore and synchronous context switch */
    r[5] = 0;
    r[7] = tail;
    r[9] = ring;
    r[11] = 1;
    r[49] = (U)(rootPage >> 32);
    r[51] = (U)rootPage;
    r[85] = 0x01000000; /* clear STOP_RING */
}

static void contextImage(volatile U *r, U ring, U tail)
{
    engineContext(r, ring, tail, BCS_BASE);
}

static U payload(U seq)
{
    return 0x35120000u ^ (seq * 0x101u);
}

static void packet(U *p, U result, U seq)
{
    /* MI_STORE_DWORD_IMM then MI_FLUSH_DW with GGTT post-sync write. */
    p[0] = 0x10400002;
    p[1] = result;
    p[2] = 0;
    p[3] = payload(seq);
    p[4] = 0x13004003;
    p[5] = (result + 64) | 4;
    p[6] = 0;
    p[7] = seq;
    p[8] = 0;
    for (U i = 9; i < 16; i++)
        p[i] = 0;
}

static int publish(volatile U *p, const U *src, U n)
{
    for (U i = 0; i < n; i++)
        p[i] = src[i];
    _mm_mfence();
    for (U i = 0; i < n; i++)
        if (p[i] != src[i])
            return 0;
    return 1;
}

#define ENG(x) (*(volatile U *)(ENGINE_VA + (x)))
#define WAKE ENG(0x1188)
#define ACK ENG(0x2044)
#define RESET ENG(0x341c)

static int pollReg(volatile U *p, U mask, U expected, Q ticks)
{
    Q start = __rdtsc();
    do {
        if ((*p & mask) == expected)
            return 1;
        _mm_pause();
    } while (__rdtsc() - start < ticks);
    return 0;
}

static int resetBlitter(void)
{
    if (RESET)
        return 0;
    ENG(0xd0) = 0x10001;
    int ok = pollReg(&ENG(0xd0), 2, 2, 150000000ULL);
    if (ok) {
        RESET = 8;
        ok = pollReg(&RESET, 8, 0, 300000000ULL);
    }
    ENG(0xd0) = 0x10000;
    if (ok && pollReg(&ENG(0x9c), 512, 512, 150000000ULL)) {
        resets++;
        return 1;
    }
    return 0;
}

static int fenceWait(volatile U *p, U seq)
{
    if (!pollReg(p + 16, ~0u, seq, 900000000ULL))
        return 0;
    _mm_mfence();
    return *p == payload(seq) && pollReg(&ENG(0x9c), 512, 512, 300000000ULL);
}

static void bcsStatus(GpuLog log)
{
    number(log, "BCS ISSUED ", issued, 0);
    number(log, "BCS COMPLETED ", completed, 0);
    number(log, "BCS FAULTS ", hangs, 0);
    number(log, "BCS RESETS ", resets, 0);
    number(log, "GGTT PAGE MASK HEX ", usedPages, 1);
    if (quarantine)
        log("BCS PINNED - REBOOT");
}

static U holding;
static U bmapped, bwake, bowned, bctx, bring, bres, bhws, bmode, bmi, btouched;
static int setupVm(void);
static void closeVm(void);
static void releaseEngine(void);
static int request2d;

static void runBcs(GpuLog log)
{
    static const U offsets[] = {BCS_BASE, 0xa000, 0x130000, 0x9000};
    U mapped = 0, wake = 0, owned = 0, ctx = 0, ring = 0, res = 0, hws = 0, mode = 0, mi = 0;
    U touched = 0, first = 0, initial = completed;
    if (enabled || stuck || planeMem || quarantine || ptPages || usedPages) {
        log("BCS NEEDS IDLE GOP");
        return;
    }
    log("GPUCMD 35-13-2");
    enumerateGpu();
    if (card.vendor != 0x8086 || (card.id != 0x3e91 && card.id != 0x3e92)) {
        log("BCS UNSUPPORTED DEVICE");
        return;
    }
    probeGpu();
    if (!pipeBase || !stolenCheck(log, 2)) {
        log("BCS DSM CHECK FAILED");
        return;
    }
    for (; mapped < 4; mapped++) {
        if (!mapRegion(ENGINE_VA + mapped * 4096ULL, mmio + offsets[mapped], 1)) {
            log("BCS MMIO MAP FAILED");
            goto done;
        }
    }
    if ((ACK & 1) || (WAKE & 1)) {
        log("GT WAKE BUSY");
        goto done;
    }
    WAKE = 0x10001;
    wake = 1;
    if (!pollReg(&ACK, 1, 1, 150000000ULL) || ACK == ~0u) {
        log("GT WAKE FAILED");
        goto done;
    }
    /* Gen9 EXECLIST_STATUS_LO bits 0 and 1 select lists.
     * Check queue full, both valid bits and both active bits instead. */
    mi = ENG(0x9c);
    mode = ENG(0x29c);
    {
        U el = ENG(0x234), ctl = ENG(0x3c), hw = ENG(0x80);
        U rst = RESET, rc = ENG(0xd0), why = 0;
        if (mi == ~0u || mode == ~0u || el == ~0u)
            why |= 1;
        if (!(mi & 512))
            why |= 2;
        if (ctl & 1)
            why |= 4;
        if (hw)
            why |= 8;
        if (el & 0x6001cu)
            why |= 16;
        if (rst)
            why |= 32;
        if (rc & 7)
            why |= 64;
        number(log, "BCS MI MODE HEX ", mi, 1);
        number(log, "BCS EXECLIST HEX ", el, 1);
        number(log, "BCS BLOCK MASK HEX ", why, 1);
        if (why) {
            if (why & 1)
                log("INVALID BCS REGISTER");
            if (why & 2)
                log("ENGINE NOT IDLE");
            if (why & 4)
                number(log, "RING ENABLED HEX ", ctl, 1);
            if (why & 8)
                number(log, "HWS IN USE HEX ", hw, 1);
            if (why & 16)
                log("EXECLIST FULL VALID OR ACTIVE");
            if (why & 32)
                number(log, "GT RESET HEX ", rst, 1);
            if (why & 64)
                number(log, "ENGINE RESET HEX ", rc, 1);
            goto done;
        }
    }
    rootPage = AllocatePhysicalPage();
    if (!rootPage || rootPage >= (1ULL << 39)) {
        log("NO PPGTT ROOT");
        goto done;
    }
    memset((void *)rootPage, 0, 4096);
    if (request2d && !setupVm()) {
        log("BLT VM FAILED");
        goto done;
    }
    ctx = takePages(4);
    ring = takePages(1);
    res = takePages(1);
    hws = takePages(1);
    if (request2d && takePages(9) != ARENA + 7 * 4096) {
        log("BLT CONTEXT ALLOCATION FAILED");
        goto done;
    }
    if (!ctx || !ring || !res || !hws) {
        log("BCS ALLOCATION FAILED");
        goto done;
    }
    for (U i = 0; i < (request2d ? 16u : 7u) * 1024; i++) {
        if (cpuPtr(ctx)[i] != ((U *)backup)[i]) {
            log("DSM CHANGED");
            goto done;
        }
    }
    touched = 1;
    for (U i = 0; i < (request2d ? 16u : 7u) * 1024; i++)
        cpuPtr(ctx)[i] = 0;
    _mm_mfence();
    for (U i = 0; i < (request2d ? 16u : 7u) * 1024; i++)
        if (cpuPtr(ctx)[i]) {
            log("ARENA CLEAR FAILED");
            goto done;
        }
    static U image[1024];
    contextImage(image, ring, 256);
    if (!publish(cpuPtr(ctx) + 1024, image, 1024)) {
        log("CONTEXT VERIFY FAILED");
        goto done;
    }
    if (issued > ~0u - 4u) {
        log("FENCE EXHAUSTED");
        goto done;
    }
    first = issued + 1;
    for (U job = 0; job < 4; job++) {
        U words[16];
        packet(words, res + job * 128, first + job);
        if (!publish(cpuPtr(ring) + 16 * job, words, 16)) {
            log("RING VERIFY FAILED");
            goto done;
        }
        if (cpuPtr(res)[job * 32] || cpuPtr(res)[job * 32 + 16]) {
            log("RESULT CLEAR FAILED");
            goto done;
        }
    }
    owned = 1;
    ENG(0x80) = hws;
    ENG(0x29c) = 0x88008000u;
    ENG(0x9c) = 0x01000000;
    if (ENG(0x80) != hws || !(ENG(0x29c) & 0x8000)) {
        log("BCS INIT FAILED");
        goto done;
    }
    _mm_mfence();
    issued += 4;
    ENG(0x230) = 0;
    ENG(0x230) = 0;
    ENG(0x230) = 1;
    ENG(0x230) = ctx | 0x119u;
    (void)ENG(0x234);
    for (U job = 0; job < 4; job++) {
        volatile U *result = cpuPtr(res) + job * 32;
        if (!fenceWait(result, first + job)) {
            hangs++;
            log("FENCE OR IDLE FAILED");
            number(log, "BCS HEAD HEX ", ENG(0x34), 1);
            number(log, "BCS TAIL HEX ", ENG(0x30), 1);
            number(log, "BCS ERROR HEX ", ENG(0xb0), 1);
            break;
        }
        completed++;
        number(log, "GPU RESULT HEX ", result[0], 1);
        number(log, "GPU FENCE ", result[16], 0);
    }
done:
    bmapped = mapped;
    bwake = wake;
    bowned = owned;
    bctx = ctx;
    bring = ring;
    bres = res;
    bhws = hws;
    bmode = mode;
    bmi = mi;
    btouched = touched;
    if (request2d && completed - initial == 4) {
        holding = 1;
        return;
    }
    releaseEngine();
    bcsStatus(log);
    log(!quarantine && completed - initial == 4 ? "BCS 4 JOBS PASS" : "BCS TEST INCOMPLETE");
}

static void releaseEngine(void)
{
    U mapped = bmapped, wake = bwake, owned = bowned, ctx = bctx, ring = bring, res = bres,
      hws = bhws;
    U mode = bmode, mi = bmi, touched = btouched;
    holding = 0;
    if (owned) {
        /* Retire the resident context before releasing any backing page. */
        if (!resetBlitter())
            quarantine = 1;
        else {
            ENG(0x80) = 0;
            ENG(0x29c) = 0x88000000u | (mode & 0x8800);
            ENG(0x9c) = 0x01000000u | (mi & 256);
            if (ENG(0x80) || (ENG(0x3c) & 1))
                quarantine = 1;
        }
    }
    if (wake) {
        WAKE = 0x10000;
        (void)pollReg(&ACK, 1, 0, 150000000ULL);
    }
    while (mapped)
        UnmapPage(ENGINE_VA + 4096ULL * (--mapped));
    if (!quarantine) {
        closeVm();
        if (rootPage)
            FreePhysicalPage(rootPage);
        rootPage = 0;
        givePages(ARENA + 7 * 4096);
        givePages(hws);
        givePages(res);
        givePages(ring);
        givePages(ctx);
        if (!touched) {
            while (backupPages)
                FreePhysicalPage(backup + 4096ULL * (--backupPages));
            backup = 0;
        }
        unbind();
    }
}
