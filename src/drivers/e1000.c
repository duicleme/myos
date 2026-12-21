// QEMU 82540EM legacy descriptor rings, indexed I/O BAR.
#include "tcpip.h"
#include "physical_memory.h"
#include <intrin.h>
typedef unsigned U;
typedef unsigned long long Q;
static unsigned short io;

static void wr(U reg, U v)
{
    __outdword(io, reg);
    __outdword((unsigned short)(io + 4), v);
}

static U rd(U reg)
{
    __outdword(io, reg);
    return __indword((unsigned short)(io + 4));
}

static Q pages[10];
static U ti, ri;

static int sendFrame(const Octet *f, U n)
{
    if (n < 14 || n > 1514)
        return 0;
    volatile U *d = (volatile U *)pages[0] + 4 * ti;
    volatile Octet *p = (volatile Octet *)pages[1];
    for (U i = 0; i < n; i++)
        p[i] = f[i];
    d[0] = (U)pages[1];
    d[1] = (U)(pages[1] >> 32);
    d[2] = 0x0b000000 | n;
    d[3] = 0;
    _mm_mfence();
    ti = (ti + 1) & 7;
    wr(0x3818, ti);
    for (U j = 0; j < 5000000; j++) {
        if (d[3] & 1)
            return !(d[3] & 14);
        _mm_pause();
    }
    return 0;
}

static U receive(Octet *f)
{
    volatile U *d = (volatile U *)(pages[0] + 128) + 4 * ri;
    if (!(d[3] & 1))
        return 0;
    _mm_mfence();
    U n = d[2] & 65535;
    if (n > 1514 || !(d[3] & 2) || (d[3] & 0x9700))
        n = 0;
    volatile Octet *p = (volatile Octet *)pages[2 + ri];
    for (U i = 0; i < n; i++)
        f[i] = p[i];
    d[3] = 0;
    _mm_mfence();
    wr(0x2818, ri);
    ri = (ri + 1) & 7;
    return n;
}

static void ring(U r, Q base)
{
    wr(r, (U)base);
    wr(r + 4, (U)(base >> 32));
    wr(r + 8, 128);
    wr(r + 16, 0);
    wr(r + 24, 0);
}

int E1000Session(const PciDevice *p, NetSession run, NetworkLog log)
{
    U saved = __indword(0xcf8),
      cfg = 0x80000004u | (p->bus << 16) | (p->device << 11) | (p->function << 8);
    NetLink link = {{0}, sendFrame, receive};
    int ok = 0;
    U count = 0;
    if (!(p->bars[1] & 1) || !(p->bars[1] & 0xfffcu) || p->bars[1] > 65535) {
        log("E1000 I/O BAR UNAVAILABLE");
        return 0;
    }
    io = (unsigned short)(p->bars[1] & ~3u);
    __outdword(0xcf8, cfg);
    unsigned short old = __inword(0xcfc);
    __outword(0xcfc, (unsigned short)((old | 0x401) & ~4u));
    wr(0xd8, ~0u);
    wr(0x100, 0);
    wr(0x400, 0);
    rd(8);
    for (; count < 10; count++) {
        pages[count] = AllocatePhysicalPage();
        if (!pages[count])
            goto done;
    }
    for (U i = 0; i < 1024; i++)
        ((volatile U *)pages[0])[i] = 0;
    U lo = rd(0x5400), hi = rd(0x5404);
    if (!(hi & 0x80000000) || lo == ~0u) {
        log("E1000 MAC UNAVAILABLE");
        goto done;
    }
    for (U i = 0; i < 6; i++)
        link.mac[i] = (Octet)((i < 4 ? lo : hi) >> (8 * (i % 4)));
    for (U i = 0; i < 8; i++)
        ((volatile Q *)(pages[0] + 128))[2 * i] = pages[2 + i];
    ti = ri = 0;
    wr(0, rd(0) | 64);
    ring(0x3800, pages[0]);
    ring(0x2800, pages[0] + 128);
    _mm_mfence();
    __outdword(0xcf8, cfg);
    __outword(0xcfc, (unsigned short)(old | 0x405));
    wr(0x2818, 7);
    wr(0x410, 0x60200a);
    wr(0x400, 0x4010a);
    wr(0x100, 0x4008002);
    log("82540EM / POLLING");
    ok = run(&link, log);
done:
    wr(0x100, 0);
    wr(0x400, 0);
    rd(8);
    __outdword(0xcf8, cfg);
    __outword(0xcfc, (unsigned short)(old & ~4u));
    if (!(__inword(0xcfc) & 4)) {
        while (count)
            FreePhysicalPage(pages[--count]);
    } else {
        log("DMA STOP FAILED - PAGES RESERVED");
        ok = 0;
    }
    __outdword(0xcf8, saved);
    return ok;
}
