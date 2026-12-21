/* MyOS 35. The firmware owns timings, DDI and HDMI sound. Never reset the GT.
 * The optional Gen9 display path uses only unbound GGTT slots, a linear
 * primary plane and a readback-verified second scanout. */
#include "gpu.h"
#include "pci.h"
#include "physical_memory.h"
#include "virtual_memory.h"
#include "graphics.h"
#include <intrin.h>
#include <string.h>
typedef unsigned U;
typedef unsigned long long Q;
#define IO (VMM_BASE + 0x160000ULL)
#define GTT (IO + 0x4000)
#define FIFO (IO + 0x10000)
#define CURSOR_PAGES 4u
#define FLUSH_VA (IO + 0x3000)
#define GTT_ALIAS (IO + 0xc000)
static U slot, frameTimeouts, syncFlips, firstFrame;
static int probed, enumerated, flipVerified;
#define SLOT slot
#define SURFACE_MASK 0xfffff000u
#define PLANE_MASK 0x8f001c03u

static U liveAddress(U raw)
{
    return raw & SURFACE_MASK;
}

#define R(x) (*(volatile U *)(pipeBase + (x)))
static PciDevice card;
static const Framebuffer *screen;
static Q pipeBase, mmio, aperture, surfaceBytes;
static U orig, front, flips, mode3d, enabled, stuck, svga, commands;
static Q planeMem;
static volatile Q *ptes;
static U ptPages, hwCursor;
static unsigned short port;
static const char *status = "GOP / CPU";

static void number(GpuLog log, const char *label, Q val, int hex)
{
    char buf[75], digits[21];
    int p = 0, n = 0;
    while (*label && p < 48)
        buf[p++] = *label++;
    U base = hex ? 16 : 10;
    do {
        digits[n++] = "0123456789ABCDEF"[val % base];
        val /= base;
    } while (val);
    while (n)
        buf[p++] = digits[--n];
    buf[p] = 0;
    log(buf);
}

static void detect(const PciDevice *p, void *unused)
{
    (void)unused;
    if (p->classCode != 3)
        return;
    if (!card.vendor || (p->vendor == 0x8086 && p->bus == 0 && p->device == 2 && p->function == 0))
        card = *p;
}

static U cfgAt(U bus, U dev, U fn, U index)
{
    U saved = __indword(0xcf8);
    __outdword(0xcf8, 0x80000000u | (bus << 16) | (dev << 11) | (fn << 8) | index);
    U v = __indword(0xcfc);
    __outdword(0xcf8, saved);
    return v;
}

static U cfg(U index)
{
    return cfgAt(card.bus, card.device, card.function, index);
}

static Q bar(U n)
{
    U v = card.bars[n];
    if (v & 1)
        return 0;
    return (v & ~15u) | ((v & 6) == 4 ? (Q)card.bars[n + 1] << 32 : 0);
}

static int mapRegion(Q va, Q pa, U count)
{
    if (!pa || (pa & 4095))
        return 0;
    for (U i = 0; i < count; i++)
        if (!MapMmioPage(va + i * 4096, pa + i * 4096)) {
            while (i)
                UnmapPage(va + (--i) * 4096);
            return 0;
        }
    return 1;
}

static U get(U i)
{
    __outdword(port, i);
    return __indword((unsigned short)(port + 1));
}

static void set(U i, U v)
{
    __outdword(port, i);
    __outdword((unsigned short)(port + 1), v);
}

static int syncFifo(void)
{
    Q t = __rdtsc();
    set(21, 1);
    while (get(22)) {
        if (__rdtsc() - t > 450000000ULL)
            return 0;
        _mm_pause();
    }
    return 1;
}

static int submit(U *data, U count)
{
    volatile U *f = (volatile U *)FIFO;
    if (!svga || !syncFifo() || f[0] < 16 || f[1] > 65536 || f[0] + 10240 > f[1] || f[2] != f[3] ||
        f[2] < f[0] || f[2] >= f[1] || ((f[0] | f[1] | f[2]) & 3))
        return 0;
    U at = f[2];
    for (U i = 0; i < count; i++) {
        f[at / 4] = data[i];
        at += 4;
        if (at == f[1])
            at = f[0];
    }
    _mm_mfence();
    f[2] = at;
    _mm_mfence();
    if (!syncFifo() || f[3] != at) {
        svga = 0;
        status = "SVGA TIMEOUT / CPU";
        return 0;
    }
    commands++;
    return 1;
}

static void vmInit(void)
{
    status = "SVGA II / GOP";
    if (!(card.bars[0] & 1) || (cfg(4) & 3) != 3)
        return;
    port = (unsigned short)(card.bars[0] & ~3u);
    if (!port)
        return;
    set(0, 0x90000002u);
    if (get(0) != 0x90000002u || get(7) != 32 || (get(17) & 3) != 3 || get(19) != 65536 ||
        bar(1) + get(14) != (Q)screen->pixels || screen->width != screen->stride)
        return;
    if (!mapRegion(FIFO, bar(2), 16))
        return;
    if (!get(1)) {
        set(2, screen->width);
        set(3, screen->height);
        set(7, 32);
        set(1, 1);
    }
    if (get(2) != screen->width || get(3) != screen->height || get(12) != screen->stride * 4)
        return;
    if (!get(20)) {
        volatile U *f = (volatile U *)FIFO;
        f[0] = 4096;
        f[1] = 65536;
        f[2] = f[3] = 4096;
        _mm_mfence();
        set(20, 1);
    }
    if (get(20) && syncFifo()) {
        svga = 1;
        status = "SVGA II / FIFO 2D";
    }
}

void GpuInit(const Framebuffer *f)
{
    if (screen)
        return;
    screen = f;
    status = "GOP / CPU - GPU NOT PROBED";
}

static void enumerateGpu(void)
{
    if (!enumerated) {
        enumerated = 1;
        PciEnumerate(detect, 0);
    }
}

static void probeGpu(void)
{
    const Framebuffer *f = screen;
    if (!f || probed)
        return;
    probed = 1;
    enumerateGpu();
    status = "GOP / CPU - GPU PROBED";
    if (card.vendor == 0x15ad && card.id == 0x0405) {
        vmInit();
        return;
    }
    if (card.vendor != 0x8086 || card.bus || card.device != 2 || card.function ||
        (card.id & 0xff00) != 0x3e00 || (cfg(4) & 2) == 0)
        return;
    mmio = bar(0);
    aperture = bar(2);
    status = "INTEL COFFEE LAKE / GOP";
    if (!mmio || !aperture || !mapRegion(IO, mmio + 0x70000, 3))
        return;
    for (U i = 0; i < 3; i++) {
        pipeBase = IO + i * 4096;
        U c = R(0x180), size = R(0x190), stride = R(0x188) & 0x3ff;
        orig = R(0x19c) & SURFACE_MASK;
        if ((c & PLANE_MASK) != 0x84000000u || R(0x1a4) || liveAddress(R(0x1ac)) != orig ||
            (orig & 4095) || aperture + orig != (Q)f->pixels || stride * 16 != f->stride ||
            size != ((f->height - 1) << 16 | (f->width - 1)) || f->stride < f->width)
            continue;
        status = "INTEL LINEAR PLANE / GOP";
        return;
    }
    pipeBase = 0;
}

void GpuSurface(int add, Q bytes)
{
    if (add)
        surfaceBytes += bytes;
    else if (surfaceBytes >= bytes)
        surfaceBytes -= bytes;
}

int GpuFill(const Framebuffer *f, int x, int y, int w, int h, U color)
{
    if (GpuBltFill(f, x, y, w, h, color))
        return 1;
    if (!svga || !screen || f->pixels != screen->pixels || x < 0 || y < 0 || w <= 0 || h <= 0 ||
        (Q)x + w > screen->width || (Q)y + h > screen->height)
        return 0;
    U cmd[] = {2, color, (U)x, (U)y, (U)w, (U)h};
    return submit(cmd, 6);
}

/* Coffee Lake plane base writes latch at vblank. Confirm both the
   frame transition and live surface before reusing a scanout. */
static int waitEdge(U before, U offset, int live)
{
    Q begin = __rdtsc();
    for (;;) {
        if (R(0x40) != before && (!live || liveAddress(R(0x1ac)) == offset))
            return 1;
        if (__rdtsc() - begin > 450000000ULL) {
            frameTimeouts++;
            return 0;
        }
        _mm_pause();
    }
}

static int latch(U offset)
{
    _mm_mfence();
    R(0x19c) = offset;
    if (R(0x19c) != offset)
        return 0;
    U before = R(0x40);
    return waitEdge(before, offset, 1);
}

static int emptyRange(volatile Q *entries, U n)
{
    for (U i = 0; i < n; i++)
        if (entries[i])
            return 0;
    return 1;
}

static void dropTable(void)
{
    while (ptPages)
        UnmapPage(GTT + 4096ULL * (--ptPages));
    ptes = 0;
}

static U tableMiB(void)
{
    U val = cfg(0x50), bits = (val >> 6) & 3u;
    return val == ~0u || !bits ? 0 : 1u << bits;
}

/* Read-only scan of the bounded low 128 MiB aperture used by 35-6.
 * Never treat a valid scratch PTE or a nonzero invalid PTE as free. */
static U scanZero, scanValid, scanOther, scanLongest, scanNeeded, scanError;
static Q scanFirst, scanLast, scanRepeatValue;
static U scanHigh, scanUnstable, scanRepeat, scanRepeatMax, scanFwValid;
static U scanChunkZero[8], scanChunkHigh[8];
/* Diagnostic only: bits above the Gen9 physical address field are suspicious.
 * Do not reclaim a repeated/scratch or invalid nonzero entry. */
#define PTE_HIGH_MASK 0xffffff8000000000ULL

static int findRange(U pages, Q bytes)
{
    U run = 0, begin = 0, found = 0, have = 0;
    U mib = tableMiB(), limit = 128u * 256u;
    scanZero = scanValid = scanOther = scanLongest = scanError = 0;
    scanFirst = scanLast = scanRepeatValue = 0;
    scanNeeded = pages;
    scanHigh = scanUnstable = scanRepeat = scanRepeatMax = scanFwValid = 0;
    memset(scanChunkZero, 0, sizeof(scanChunkZero));
    memset(scanChunkHigh, 0, sizeof(scanChunkHigh));
    Q previous = 0;
    U repeated = 0;
    if (!mib || !pages || pages > 4096 || ptPages) {
        scanError = 1;
        return 0;
    }
    if (limit > (mib * 1024u * 1024u) / 8u)
        limit = (mib * 1024u * 1024u) / 8u;
    for (U base = 0; base < limit; base += 512) {
        if (!mapRegion(GTT, mmio + 0x800000ULL + (Q)base * 8, 1)) {
            scanError = 2;
            return 0;
        }
        volatile Q *e = (volatile Q *)GTT;
        for (U j = 0; j < 512 && base + j < limit; j++) {
            U i = base + j;
            Q v = e[j], addr = (Q)i * 4096;
            if (i == 0)
                scanFirst = v;
            scanLast = v;
            if (!v) {
                scanZero++;
                scanChunkZero[i / 4096]++;
            } else if (v & 1)
                scanValid++;
            else
                scanOther++;
            if (v & PTE_HIGH_MASK) {
                scanHigh++;
                scanChunkHigh[i / 4096]++;
            }
            if (e[j] != v)
                scanUnstable++;
            if (addr >= (Q)orig && addr < (Q)orig + bytes && (v & 1) && !(v & PTE_HIGH_MASK))
                scanFwValid++;
            if (v && i && v == previous)
                repeated++;
            else
                repeated = v ? 1 : 0;
            if (repeated > scanRepeatMax) {
                scanRepeatMax = repeated;
                scanRepeatValue = v;
            }
            if (repeated == 2)
                scanRepeat++;
            previous = v;
            /* Preserve low 16 MiB and the complete firmware scanout. */
            if (v || addr < 16ULL * 1024 * 1024 || (addr < (Q)orig + bytes && addr + 4096 > orig)) {
                run = 0;
                continue;
            }
            if (!run)
                begin = i;
            run++;
            if (run > scanLongest)
                scanLongest = run;
            if (run >= pages && !have) {
                found = begin;
                have = 1;
            }
        }
        UnmapPage(GTT);
    }
    /* Refuse all writes if the table contains implausible or unstable data. */
    if (scanHigh || scanUnstable) {
        scanError = 6;
        return 0;
    }
    if (scanFwValid != (U)((bytes + 4095) / 4096)) {
        scanError = 7;
        return 0;
    }
    if (!have)
        return 0;
    U offset = found & 511u, maps = (offset + pages + 511) / 512;
    if (maps > 8) {
        scanError = 3;
        return 0;
    }
    if (!mapRegion(GTT, mmio + 0x800000ULL + (Q)(found - offset) * 8, maps)) {
        scanError = 4;
        return 0;
    }
    ptPages = maps;
    ptes = (volatile Q *)GTT + offset;
    if (!emptyRange(ptes, pages)) {
        dropTable();
        scanError = 5;
        return 0;
    }
    slot = found * 4096u;
    return 1;
}

/* Read-only boundary diagnostics. Two distinct uncached aliases of the same
 * physical page must agree; this does not establish ownership of a GGTT slot. */
static void boundaryCheck(GpuLog log)
{
    static const U indices[] = {0, 1279, 1280, 4096, 15872, 16383, 16384, 16385, 16896, 32767};
    U mismatch = 0, failed = 0;
    number(log, "HOST GGC HEX ", cfgAt(0, 0, 0, 0x50), 1);
    number(log, "HOST BDSM HEX ", cfgAt(0, 0, 0, 0xb0), 1);
    number(log, "HOST BGSM HEX ", cfgAt(0, 0, 0, 0xb4), 1);
    number(log, "GPU GGC GGMS ", (cfg(0x50) >> 6) & 3, 0);
    number(log, "HOST GGC GGMS ", (cfgAt(0, 0, 0, 0x50) >> 6) & 3, 0);
    number(log, "BAR0 RAW LO ", card.bars[0], 1);
    number(log, "BAR0 RAW HI ", card.bars[1], 1);
    number(log, "BAR2 RAW LO ", card.bars[2], 1);
    number(log, "BAR2 RAW HI ", card.bars[3], 1);
    for (U k = 0; k < sizeof(indices) / sizeof(indices[0]); k++) {
        U i = indices[k], off = (i & 511) * 8;
        Q pa = mmio + 0x800000ULL + (Q)(i & ~511u) * 8;
        number(log, "PTE INDEX ", i, 0);
        number(log, "PTE PA HEX ", pa + off, 1);
        if (!mapRegion(GTT, pa, 1)) {
            failed++;
            continue;
        }
        if (!mapRegion(GTT_ALIAS, pa, 1)) {
            UnmapPage(GTT);
            failed++;
            continue;
        }
        Q a = TranslateAddress(GTT + off), b = TranslateAddress(GTT_ALIAS + off);
        Q x = *(volatile Q *)(GTT + off), y = *(volatile Q *)(GTT_ALIAS + off);
        number(log, "PTE VALUE HEX ", x, 1);
        if (a != pa + off || b != pa + off || x != y) {
            mismatch++;
            number(log, "  ALIAS PA HEX ", b, 1);
            number(log, "  ALIAS VALUE HEX ", y, 1);
        }
        UnmapPage(GTT_ALIAS);
        UnmapPage(GTT);
    }
    number(log, "ALIAS MISMATCH ", mismatch, 0);
    number(log, "ALIAS MAP FAIL ", failed, 0);
}

static void copyRegion(volatile U *dst, const Framebuffer *from, Rect r)
{
    for (int y = r.y; y < r.y + r.h; y++) {
        volatile U *d = dst + y * screen->stride + r.x;
        const volatile U *s = from->pixels + y * from->stride + r.x;
        for (int j = 0; j < r.w; j++)
            d[j] = s[j];
    }
}

static Q backup;
static U backupPages;

static void unbind(void)
{
    if (backup) {
        volatile U *dst = (volatile U *)planeMem;
        for (U i = 0; i < backupPages * 1024; i++)
            dst[i] = ((U *)backup)[i];
        _mm_mfence();
        while (backupPages)
            FreePhysicalPage(backup + 4096ULL * (--backupPages));
        backup = 0;
    }
    UnmapScanout();
    planeMem = 0;
}

static void restore(void)
{
    if (!enabled && !stuck)
        return;
    enabled = 0;
    stuck = 0;
    _mm_mfence();
    if ((!latch(orig) && !latch(orig)) || !waitEdge(R(0x40), orig, 1)) {
        stuck = 1;
        status = "RESTORE TIMEOUT / MEMORY PINNED";
        return;
    }
    front = 0;
    unbind();
    if (!stuck)
        status = "INTEL GOP RESTORED";
}

void GpuEndDesktop(void)
{
    GpuBltStop();
    restore();
}

static int clipped(Rect *r)
{
    if (r->x < 0) {
        r->w += r->x;
        r->x = 0;
    }
    if (r->y < 0) {
        r->h += r->y;
        r->y = 0;
    }
    if (r->x + r->w > (int)screen->width)
        r->w = (int)screen->width - r->x;
    if (r->y + r->h > (int)screen->height)
        r->h = (int)screen->height - r->y;
    return r->w > 0 && r->h > 0;
}

int GpuPresent(const Framebuffer *dest, const Framebuffer *src, Rect r)
{
    if (stuck && planeMem && dest->pixels == screen->pixels && clipped(&r)) {
        copyRegion((volatile U *)planeMem, src, r);
        return 0;
    }
    if (!enabled || dest->pixels != screen->pixels || !clipped(&r))
        return 0;
    if (firstFrame) {
        r = (Rect){0, 0, (int)screen->width, (int)screen->height};
        firstFrame = 0;
    }
    U next = front ? orig : SLOT;
    volatile U *other = (volatile U *)planeMem;
    copyRegion(front ? screen->pixels : other, src, r);
    _mm_mfence();
    if (!latch(next)) {
        flipVerified = 0;
        restore();
        if (stuck)
            copyRegion(other, src, (Rect){0, 0, (int)screen->width, (int)screen->height});
        copyRegion(screen->pixels, src, (Rect){0, 0, (int)screen->width, (int)screen->height});
        if (!stuck)
            status = "FLIP TIMEOUT / CPU";
        return 0;
    }
    front = !front;
    flips++;
    syncFlips++;
    copyRegion(front ? screen->pixels : other, src, r);
    status = "INTEL PLANE FLIP ACTIVE";
    return 1;
}

/* The compositor includes the pointer in the synchronized image. */
int GpuPointer(int x, int y, int scale)
{
    (void)x;
    (void)y;
    (void)scale;
    return 0;
}

/* Read-only Coffee Lake scanline polling. Never change firmware timings. */
static Q scanBudget;
static U scanWaits, scanTimeouts;

void GpuVideoSync(int active, Q ticksPerMs)
{
    scanBudget = 0;
    if (!active || !screen || stuck || !ticksPerMs) return;
    if (!probed) {
        enumerateGpu();
        if (card.vendor != 0x8086 || (card.id & 0xff00) != 0x3e00) return;
        probeGpu();
    }
    if (pipeBase && !enabled) scanBudget = ticksPerMs * 20;
}

/* Direct GOP writes have no page latch. Start just after scanout leaves
 * the dirty rows, so the next scan has almost a frame to catch up. */
void GpuWaitScan(Rect r)
{
    if (!scanBudget || !pipeBase || enabled || stuck || r.w < 160 || r.h < 90 || !clipped(&r))
        return;
    U bottom = (U)(r.y + r.h), h = screen->height;
    Q begin = __rdtsc();
    for (;;) {
        U line = R(0) & 8191u;
        if (line > h + 1024) break;
        if (line >= bottom) {
            scanWaits++;
            return;
        }
        if (__rdtsc() - begin >= scanBudget) break;
        for (int k = 0; k < 24; k++) _mm_pause();
    }
    /* A frozen or invalid scan counter must not stall every frame. */
    scanTimeouts++;
    scanBudget = 0;
}
void GpuUpdate(void)
{
    if (svga) {
        U cmd[] = {1, 0, 0, screen->width, screen->height};
        submit(cmd, 5);
    }
}

static void test2D(GpuLog log)
{
    if (!screen || screen->width < 32 || screen->height < 8)
        return;
    if (svga) {
        U save[32], ok = 1;
        for (U j = 0; j < 32; j++)
            save[j] = screen->pixels[j];
        U cmd[] = {3, 0, 0, 16, 0, 16, 1};
        U color = GfxRGB(screen, 0x2fc8ad);
        if (!GpuFill(screen, 0, 0, 16, 1, color) || !submit(cmd, 7))
            ok = 0;
        for (U j = 0; j < 32; j++) {
            if ((screen->pixels[j] & 0xffffff) != (color & 0xffffff))
                ok = 0;
            screen->pixels[j] = save[j];
        }
        GpuUpdate();
        log(ok ? "SVGA FILL COPY PASS" : "SVGA FILL COPY FAILED");
        if (!ok) {
            svga = 0;
            status = "SVGA TEST FAILED / CPU";
        }
    } else {
        U buf[32 * 8] = {0};
        Framebuffer a = *screen;
        a.pixels = buf;
        a.width = a.stride = 32;
        a.height = 8;
        a.size = sizeof buf;
        GfxFill(&a, -3, 2, 10, 2, 0x338877);
        log(buf[64] == 0x338877 && buf[70] == 0x338877 && !buf[71] && !buf[128] ? "CPU CLIP PASS"
                                                                                : "CPU CLIP FAIL");
    }
}

static int eq(const char *a, const char *b)
{
    while (*a && *b) {
        char c = *a++;
        if (c >= 'a' && c <= 'z')
            c -= 32;
        if (c != *b++)
            return 0;
    }
    return !*a && !*b;
}

static Q animTime;
static U frame3d;

int GpuAnimate(void)
{
    if (!mode3d || __rdtsc() - animTime < 110000000ULL)
        return 0;
    animTime = __rdtsc();
    frame3d++;
    return 1;
}

static void checkDisplay(GpuLog log)
{
    if (!pipeBase) {
        log("NO MATCHING INTEL LINEAR PIPE");
        number(log, "APERTURE HEX ", aperture, 1);
        if (card.vendor == 0x8086 && mmio && aperture && (card.id & 0xff00) == 0x3e00 &&
            TranslateAddress(IO) == mmio + 0x70000) {
            for (U i = 0; i < 3; i++) {
                volatile U *p = (volatile U *)(IO + i * 4096);
                number(log, "PIPE ", i, 0);
                number(log, "  CTL HEX ", p[0x180 / 4], 1);
                number(log, "  LIVE HEX ", p[0x1ac / 4], 1);
                number(log, "  LIVE ADDR ", liveAddress(p[0x1ac / 4]), 1);
                number(log, "  SURF HEX ", p[0x19c / 4], 1);
                number(log, "  STRIDE RAW ", p[0x188 / 4], 1);
                number(log, "  SIZE HEX ", p[0x190 / 4], 1);
                number(log, "  OFFSET HEX ", p[0x1a4 / 4], 1);
                U fail = 0;
                if ((p[0x180 / 4] & PLANE_MASK) != 0x84000000u)
                    fail |= 1;
                if (p[0x1a4 / 4])
                    fail |= 2;
                U base = p[0x19c / 4] & SURFACE_MASK;
                if (liveAddress(p[0x1ac / 4]) != base)
                    fail |= 4;
                if (aperture + base != (Q)screen->pixels)
                    fail |= 8;
                if ((p[0x188 / 4] & 0x3ff) * 16 != screen->stride)
                    fail |= 16;
                if (p[0x190 / 4] != ((screen->height - 1) << 16 | (screen->width - 1)))
                    fail |= 32;
                if (screen->stride < screen->width)
                    fail |= 64;
                number(log, "  REJECT MASK ", fail, 1);
            }
        }
        return;
    }
    number(log, "PCI BAR0 HEX ", mmio, 1);
    number(log, "PCI BAR2 HEX ", aperture, 1);
    number(log, "PCI GGC HEX ", cfg(0x50), 1);
    number(log, "PCI BDSM HEX ", cfg(0x5c), 1);
    number(log, "GPU CFG70 HEX ", cfg(0x70), 1);
    number(log, "GGTT BASE HEX ", mmio + 0x800000ULL, 1);
    number(log, "GGTT TABLE MIB ", tableMiB(), 0);
    number(log, "PIPE ", (pipeBase - IO) / 4096, 0);
    number(log, "FW SURFACE HEX ", orig, 1);
    U start = R(0x40);
    int edge = waitEdge(start, 0, 0);
    number(log, "FRAME DELTA ", R(0x40) - start, 0);
    log(edge ? "VBLANK COUNTER OK" : "VBLANK TIMEOUT");
    if (stuck || enabled)
        return;
    Q bytes = (Q)screen->stride * screen->height * 4;
    number(log, "SCANOUT WIDTH ", screen->width, 0);
    number(log, "SCANOUT HEIGHT ", screen->height, 0);
    number(log, "SCANOUT KIB ", bytes / 1024, 0);
    number(log, "GOP SIZE KIB ", screen->size / 1024, 0);
    if (!bytes || bytes > 12 * 1024 * 1024) {
        log("INVALID SCANOUT SIZE");
        return;
    }
    int ok = findRange((U)((bytes + 4095) / 4096) + CURSOR_PAGES, bytes);
    number(log, "GGTT NEED PAGES ", scanNeeded, 0);
    number(log, "GGTT ZERO PTE ", scanZero, 0);
    number(log, "GGTT VALID PTE ", scanValid, 0);
    number(log, "GGTT OTHER PTE ", scanOther, 0);
    number(log, "GGTT LONGEST FREE ", scanLongest, 0);
    number(log, "GGTT FIRST HEX ", scanFirst, 1);
    number(log, "GGTT LAST HEX ", scanLast, 1);
    number(log, "GGTT HIGH BITS ", scanHigh, 0);
    number(log, "GGTT UNSTABLE ", scanUnstable, 0);
    number(log, "GGTT FW VALID ", scanFwValid, 0);
    number(log, "GGTT REPEAT RUNS ", scanRepeat, 0);
    number(log, "GGTT REPEAT MAX ", scanRepeatMax, 0);
    number(log, "GGTT REPEAT HEX ", scanRepeatValue, 1);
    for (U k = 0; k < 8; k++) {
        number(log, "SCAN OFFSET MIB ", k * 16, 0);
        number(log, "  ZERO ", scanChunkZero[k], 0);
        number(log, "  HIGH ", scanChunkHigh[k], 0);
    }
    number(log, "GGTT SCAN ERROR ", scanError, 0);
    if (ok) {
        dropTable();
        number(log, "FREE GGTT SLOT HEX ", slot, 1);
    } else {
        log("NO USABLE GGTT SLOT");
        status = "INTEL PLANE READY / GGTT UNAVAILABLE";
    }
}

/* Validate firmware mappings without claiming ownership of stolen memory.
 * Host GMS 2 is 64 MiB on Coffee Lake; TOLUD bounds the reservation. */
static int stolenCheck(GpuLog log, int bind)
{
    U ggc = cfgAt(0, 0, 0, 0x50), gms = (ggc >> 8) & 255u;
    Q bdsm = cfgAt(0, 0, 0, 0xb0) & 0xfff00000u;
    Q bgsm = cfgAt(0, 0, 0, 0xb4) & 0xfff00000u;
    Q tolud = cfgAt(0, 0, 0, 0xbc) & 0xfff00000u;
    Q bytes = (Q)screen->stride * screen->height * 4;
    number(log, "HOST TOLUD HEX ", tolud, 1);
    number(log, "HOST GMS ", gms, 0);
    number(log, "STOLEN BASE HEX ", bdsm, 1);
    number(log, "GTT STOLEN BASE HEX ", bgsm, 1);
    if (gms != 2 || !bdsm || !bgsm || tolud <= bdsm || bdsm <= bgsm ||
        tolud - bdsm != 64ULL * 1024 * 1024 || bdsm - bgsm != 8ULL * 1024 * 1024 ||
        tableMiB() != 8 || !bytes || bytes > 12ULL * 1024 * 1024 || orig != 0 ||
        liveAddress(R(0x1ac)) != orig) {
        log("STOLEN GEOMETRY REJECTED");
        return 0;
    }
    number(log, "STOLEN MIB ", (tolud - bdsm) >> 20, 0);
    U total = (U)((tolud - bdsm) / 4096), bad = 0, unstable = 0;
    for (U base = 0; base < total; base += 512) {
        Q pa = mmio + 0x800000ULL + (Q)base * 8;
        if (!mapRegion(GTT, pa, 1)) {
            log("STOLEN PTE MAP FAILED");
            return 0;
        }
        volatile Q *e = (volatile Q *)GTT;
        for (U j = 0; j < 512 && base + j < total; j++) {
            Q v = e[j], expected = (bdsm + (Q)(base + j) * 4096) | 1ULL;
            if (v != expected)
                bad++;
            if (e[j] != v)
                unstable++;
        }
        UnmapPage(GTT);
    }
    number(log, "STOLEN PTE CHECKED ", total, 0);
    number(log, "STOLEN PTE MISMATCH ", bad, 0);
    number(log, "STOLEN PTE UNSTABLE ", unstable, 0);
    if (bad || unstable) {
        log("STOLEN LINEAR MAP REJECTED");
        return 0;
    }
    Q fwBytes = screen->size > bytes ? screen->size : bytes;
    Q candidate = (fwBytes + 0xfffffULL) & ~0xfffffULL;
    if (bind == 2) {
        if (candidate + bytes > 0x1000000ULL)
            return 0;
        candidate = 0x1000000ULL;
    }
    if (candidate + bytes > tolud - bdsm) {
        log("NO GEOMETRIC CANDIDATE");
        return 0;
    }
    number(log, "CANDIDATE GGTT HEX ", candidate, 1);
    number(log, "CANDIDATE PHYS HEX ", bdsm + candidate, 1);
    number(log, "CANDIDATE KIB ", bind == 2 ? 64 : bytes / 1024, 0);
    log("LINEAR STOLEN MAP VERIFIED");
    if ((card.id != 0x3e91 && card.id != 0x3e92) || ((ggc >> 6) & 3) != 3 ||
        (cfg(0x5c) & 0xfff00000u) != bdsm || screen->size < bytes ||
        screen->size > 64ULL * 1024 * 1024 || R(0x19c) != 0 || R(0x180) != 0x84000000u ||
        R(0x1a4) || R(0x18c) || (R(0x188) & 1023) * 16 != screen->stride ||
        R(0x190) != ((screen->height - 1) << 16 | (screen->width - 1)) || (cfg(4) & 6) != 6 ||
        bar(2) != aperture || aperture != tolud) {
        log("UNSUPPORTED DISPLAY LAYOUT");
        return 0;
    }
    /* Only take over a single, uncompressed primary with software cursor. */
    for (U k = 0; k < 3; k++) {
        volatile U *r = (volatile U *)(IO + 4096ULL * k);
        if ((r[0x80 / 4] & 0x3fu) || (IO + 4096ULL * k != pipeBase && (r[0x180 / 4] >> 31)) ||
            (r[0x280 / 4] >> 31) || (r[0x380 / 4] >> 31)) {
            log("OTHER PLANE OR CURSOR ACTIVE");
            return 0;
        }
    }
    if (!mapRegion(GTT, mmio + 0x108000, 1))
        return 0;
    U reg = *(volatile U *)(GTT + 0x2c0);
    UnmapPage(GTT);
    number(log, "DSM RESERVED HEX ", reg, 1);
    Q end = tolud - 8ULL * 1024 * 1024;
    if (reg & 1) {
        Q reserved = reg & 0xfff00000u;
        if (reserved <= bdsm || reserved >= tolud) {
            log("BAD DSM RESERVATION");
            return 0;
        }
        if (reserved < end)
            end = reserved;
    }
    Q span = bind == 2 ? 65536ULL : ((bytes + 4095) & ~4095ULL);
    if (bdsm + candidate + span > end || FirmwareConflict(bdsm + candidate, span) ||
        FirmwareConflict(aperture + candidate, span)) {
        log("FIRMWARE RANGE CONFLICT");
        return 0;
    }
    if (!mapRegion(GTT, mmio + 0x43000, 1))
        return 0;
    U fbc = *(volatile U *)(GTT + 0x208);
    UnmapPage(GTT);
    if (fbc >> 31) {
        log("FBC ACTIVE");
        return 0;
    }
    if (!waitEdge(R(0x40), orig, 1)) {
        log("NO FRAME SIGNAL");
        return 0;
    }
    log("DSM CHECK PASS / SINGLE PLANE");
    if (!bind)
        return 1;
    slot = (U)candidate;
    planeMem = MapScanout(aperture + candidate, (U)(span >> 12));
    if (!planeMem) {
        log("BAR2 MAP FAILED");
        return 0;
    }
    volatile U *dst = (volatile U *)planeMem;
    backup = AllocatePageRun((U)(span >> 12));
    if (!backup) {
        unbind();
        log("NO SAVE MEMORY");
        return 0;
    }
    backupPages = (U)(span >> 12);
    for (U i = 0; i < backupPages * 1024; i++)
        ((U *)backup)[i] = dst[i];
    for (U i = 0; i < backupPages * 1024; i++)
        if (((U *)backup)[i] != dst[i]) {
            while (backupPages)
                FreePhysicalPage(backup + 4096ULL * (--backupPages));
            backup = 0;
            unbind();
            log("DSM CONTENT CHANGING");
            return 0;
        }
    if (bind == 2)
        return 1;
    Rect full = {0, 0, (int)screen->width, (int)screen->height};
    copyRegion(dst, screen, full);
    _mm_mfence();
    for (U y = 0; y < screen->height; y++)
        for (U x = 0; x < screen->width; x++) {
            U n = y * screen->stride + x;
            if (dst[n] != screen->pixels[n]) {
                unbind();
                log("COPY VERIFY FAILED");
                return 0;
            }
        }
    firstFrame = 1;
    front = 0;
    enabled = 1;
    status = "35-12 DSM FLIPS ARMED";
    return 1;
}

#include "bcs.inc"
#include "blt.inc"
#ifdef MYOS_VCS
#include "vcs.inc"
#endif

static int arm(GpuLog log)
{
    if (quarantine || planeMem) {
        log("GPU MEMORY BUSY");
        return 0;
    }
    if (!pipeBase || enabled || stuck || ptPages)
        return 0;
    if (!stolenCheck(log, 1)) {
        status = "DSM REJECTED / GOP";
        flipVerified = 0;
        return 0;
    }
    return 1;
}

static void testFlip(GpuLog log)
{
    if (enabled || stuck) {
        log("FLIP TEST NEEDS IDLE GPU");
        return;
    }
    if (!pipeBase) {
        log("NO MATCHING INTEL LINEAR PIPE");
        return;
    }
    flipVerified = 0;
    if (!arm(log))
        return;
    /* Both surfaces contain the same desktop. No drawing during the test. */
    int ok = 1;
    for (U j = 0; j < 4; j++) {
        U target = (j & 1) ? orig : slot;
        if (!latch(target)) {
            ok = 0;
            break;
        }
        flips++;
        syncFlips++;
    }
    restore();
    flipVerified = ok && !stuck;
    log(flipVerified ? "4 SYNC FLIPS + RESTORE PASS" : "SYNC FLIP TEST FAILED");
}

int GpuCommand(const char *line, GpuLog log)
{
#ifdef MYOS_VCS
    if (vcsCommand(line, log))
        return 1;
#endif
    if (bltCommand(line, log))
        return 1;
    if (eq(line, "GPUCMD")) {
        runBcs(log);
        return 1;
    }
    if (eq(line, "GPUFENCE")) {
        bcsStatus(log);
        return 1;
    }
    if (eq(line, "GPUCHECK")) {
        log("GPU PROBE 35-13 START");
        probeGpu();
        checkDisplay(log);
    } else if (eq(line, "GPUSTOLEN")) {
        probeGpu();
        if (pipeBase && !enabled && !stuck && !ptPages)
            stolenCheck(log, 0);
        else
            log("STOLEN TEST NEEDS IDLE INTEL PIPE");
        return 1;
    } else if (eq(line, "GPUBOUND")) {
        probeGpu();
        if (pipeBase && !enabled && !stuck && !ptPages)
            boundaryCheck(log);
        else
            log("BOUNDARY TEST NEEDS IDLE INTEL PIPE");
        return 1;
    } else if (eq(line, "GPUFLIP")) {
        probeGpu();
        testFlip(log);
        return 1;
    } else if (eq(line, "GPUON")) {
        if (!flipVerified) {
            log("GPUFLIP PASS REQUIRED");
            return 1;
        }
        if (!enabled && !arm(log)) {
            log(status);
            return 1;
        }
        log(status);
        return 1;
    } else if (eq(line, "GPUOFF")) {
        GpuBltStop();
        restore();
        mode3d = 0;
        svga = 0;
        flipVerified = 0;
    } else if (eq(line, "GPUTEST"))
        test2D(log);
    else if (eq(line, "GPU3D")) {
        mode3d = !mode3d;
        log(mode3d ? "X > APPS > GRAPHICS - CPU 3D" : "3D DEMO OFF");
        return 1;
    } else if (eq(line, "GPUINFO") || eq(line, "GPU"))
        enumerateGpu();
    else if (!eq(line, "GPUSTATUS"))
        return 0;
    log(status);
    number(log, "DISPLAY PCI HEX ", (card.vendor << 16) | card.id, 1);
    if (screen) {
        number(log, "FRAMEBUFFER HEX ", (Q)screen->pixels, 1);
        number(log, "STRIDE PIXELS ", screen->stride, 0);
    }
    number(log, "UI SURFACES KIB ", surfaceBytes / 1024, 0);
    number(log, "DSM BACK PAGES ", backupPages, 0);
    number(log, "VIDEO SCAN READY ", scanWaits, 0);
    number(log, "VIDEO SCAN TIMEOUT ", scanTimeouts, 0);
    number(log, "FLIPS ", flips, 0);
    if (pipeBase && !eq(line, "GPUSTATUS") && !eq(line, "GPUOFF")) {
        number(log, "PIPE ", (pipeBase - IO) / 4096, 0);
        number(log, "PLANE CTRL HEX ", R(0x180), 1);
        number(log, "PLANE LIVE HEX ", R(0x1ac), 1);
        log(hwCursor ? "HW CURSOR" : "SW CURSOR");
    }
    if (port) {
        number(log, "FIFO COMMANDS ", commands, 0);
    }
    if (card.vendor == 0x8086) {
        number(log, "SYNC FLIPS ", syncFlips, 0);
        number(log, "TIMEOUTS ", frameTimeouts, 0);
        log(stuck ? "RESTORE UNCONFIRMED - REBOOT" : enabled ? "VBLANK FLIP ON" : "GOP COPY");
        log("INTEL BLT / RENDER / VIDEO OFF");
    }
    log("3D + H264 / CPU");
    return 1;
}

/* Indexed mesh, perspective projection and a reusable inverse-depth attachment. */
typedef struct {
    float x, y, z;
} Vertex;

static const Vertex model[8] = {{-1, -1, -1}, {1, -1, -1}, {1, 1, -1}, {-1, 1, -1},
                                {-1, -1, 1},  {1, -1, 1},  {1, 1, 1},  {-1, 1, 1}};
static const unsigned char triangles[36] = {0, 1, 2, 0, 2, 3, 4, 6, 5, 4, 7, 6, 0, 4, 5, 0, 5, 1,
                                            2, 6, 7, 2, 7, 3, 1, 5, 6, 1, 6, 2, 3, 7, 4, 3, 4, 0};
static float depths[384 * 384];

static float sine(U a)
{
    a %= 360;
    float x = (float)(a % 180), v = x * (180 - x);
    return (a >= 180 ? -4 : 4) * v / (40500 - v);
}

static float edge(Vertex a, Vertex b, float x, float y)
{
    return (b.x - a.x) * (y - a.y) - (b.y - a.y) * (x - a.x);
}

static void raster(const Framebuffer *f, int side, int x0, int y0, Vertex a, Vertex b, Vertex c,
                   U color)
{
    float area = edge(a, b, c.x, c.y);
    if (area > -0.01f && area < 0.01f)
        return;
    int x1 = (int)a.x, x2 = x1, y1 = (int)a.y, y2 = y1;
    Vertex p[2] = {b, c};
    for (int i = 0; i < 2; i++) {
        int x = (int)p[i].x, y = (int)p[i].y;
        if (x < x1)
            x1 = x;
        if (y < y1)
            y1 = y;
        if (x > x2)
            x2 = x;
        if (y > y2)
            y2 = y;
    }
    if (x1 < 0)
        x1 = 0;
    if (y1 < 0)
        y1 = 0;
    if (x2 >= side)
        x2 = side - 1;
    if (y2 >= side)
        y2 = side - 1;
    for (int y = y1; y <= y2; y++)
        for (int x = x1; x <= x2; x++) {
            float px = (float)x + 0.5f, py = (float)y + 0.5f;
            float u = edge(b, c, px, py) / area, v = edge(c, a, px, py) / area, w = 1 - u - v;
            if (u < 0 || v < 0 || w < 0)
                continue;
            float z = u * a.z + v * b.z + w * c.z;
            if (z > depths[y * side + x]) {
                depths[y * side + x] = z;
                f->pixels[(y + y0) * f->stride + x + x0] = color;
            }
        }
}

int GpuCube(const Framebuffer *f, int h)
{
    if (!mode3d || h < 16)
        return 0;
    int side = h < (int)f->width ? h : (int)f->width;
    if (side > 384)
        side = 384;
    memset(depths, 0, (Q)side * side * sizeof(float));
    Vertex v[8];
    float s = sine(frame3d * 2), c = sine(frame3d * 2 + 90), a = sine(frame3d + 28),
          b = sine(frame3d + 118);
    for (int i = 0; i < 8; i++) {
        Vertex p = model[i];
        float x = p.x * c + p.z * s, z = p.z * c - p.x * s, y = p.y * b - z * a;
        float inv = 1.0f / (4.8f + p.y * a + z * b);
        v[i] = (Vertex){side * (0.5f + x * inv), side * (0.5f + y * inv), inv};
    }
    static const U colors[] = {0x4dd8c7, 0x657ef5, 0xffb262, 0xf07578, 0x2996c4, 0xa28af4};
    for (int i = 0; i < 36; i += 3)
        raster(f, side, ((int)f->width - side) / 2, (h - side) / 2, v[triangles[i]],
               v[triangles[i + 1]], v[triangles[i + 2]], GfxRGB(f, colors[i / 6]));
    return 1;
}
