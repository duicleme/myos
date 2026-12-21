#include "rtl8125.h"
#include "virtual_memory.h"
#include "physical_memory.h"
#include <intrin.h>
typedef unsigned int U32;
typedef unsigned long long U64;
#define MMIO (VMM_BASE + 0x80000ULL)
static volatile unsigned char *r;

static unsigned char R8(U32 o)
{
    return r[o];
}

static U32 R32(U32 o)
{
    return *(volatile U32 *)(r + o);
}

static void W16(U32 o, unsigned short v)
{
    *(volatile unsigned short *)(r + o) = v;
}

static void W8(U32 o, unsigned char v)
{
    r[o] = v;
}

static void W32(U32 o, U32 v)
{
    *(volatile U32 *)(r + o) = v;
}

static void Hex(NetworkLog log, const char *s, U64 v)
{
    char b[64];
    U32 n = 0;
    while (s[n]) {
        b[n] = s[n];
        n++;
    }
    for (U32 i = 0; i < 16; i++)
        b[n + i] = "0123456789ABCDEF"[(v >> (60 - 4 * i)) & 15];
    b[n + 16] = 0;
    log(b);
}

static void Link(NetworkLog log)
{
    unsigned char s = R8(0x6c);
    Hex(log, "PHY STATUS ", s);
    if (!(s & 2)) {
        log("LINK DOWN");
        return;
    }
    log("LINK UP");
    if (s & 0x20)
        log("SPEED 2500 MBPS");
    else if (s & 0x10)
        log("SPEED 1000 MBPS");
    else if (s & 8)
        log("SPEED 100 MBPS");
    else if (s & 4)
        log("SPEED 10 MBPS");
    else
        log("SPEED UNKNOWN");
    log(s & 1 ? "DUPLEX FULL" : "DUPLEX HALF");
}

#define CHECK(x, msg)                                                                              \
    do {                                                                                           \
        if (!(x)) {                                                                                \
            log("FAIL " msg);                                                                      \
            goto end;                                                                              \
        }                                                                                          \
        log("OK " msg);                                                                            \
    } while (0)
#include "tcpip.h"
static volatile U32 *lanTX, *lanRX;
static volatile Octet *lanOut;
static U32 lanRxIndex;
static U64 lanRxPages[8];
extern volatile unsigned long long TimerTicks;

static int emit(const Octet *f, U32 n)
{
    if (n < 14 || n > 1514 || (lanTX[0] & 0x80000000u))
        return 0;
    for (U32 i = 0; i < n; i++)
        lanOut[i] = f[i];
    lanTX[1] = 0;
    _mm_mfence();
    lanTX[0] = 0xf0000000u | n;
    _mm_mfence();
    W16(0x90, 1);
    for (U32 i = 0; i < 5000000; i++) {
        if (!(lanTX[0] & 0x80000000u))
            return 1;
        _mm_pause();
    }
    return 0;
}

static U32 pollFrame(Octet *f)
{
    U32 idx = lanRxIndex;
    volatile U32 *d = lanRX + 4 * idx;
    volatile Octet *buf = (volatile Octet *)(lanRxPages[idx / 2] + (idx % 2) * 2048);
    U32 stat = d[0];
    if (stat & 0x80000000u)
        return 0;
    _mm_mfence();
    U32 n = stat & 0x3fff;
    if (n < 18 || n > 1518 || (stat & 0x30200000) != 0x30000000)
        n = 0;
    else
        n -= 4;
    for (U32 i = 0; i < n; i++)
        f[i] = buf[i];
    d[1] = 0;
    _mm_mfence();
    d[0] = 0x80000800u | (idx == 15 ? 0x40000000u : 0);
    lanRxIndex = (idx + 1) & 15;
    return n;
}

static void silent(const char *s)
{
    (void)s;
}

int Rtl8125Test(const PciDevice *p, NetworkLog log)
{
    return RtlSession(p, 0, log);
}

int RtlSession(const PciDevice *p, NetSession run, NetworkLog report)
{
    NetworkLog log = run ? silent : report;
    U32 saved = __indword(0xcf8),
        cfg = 0x80000004u | (p->bus << 16) | (p->device << 11) | (p->function << 8);
    U32 cmd, bar = p->bars[2];
    U64 base = bar & ~15u, tx = 0, rx = 0;
    int mapped = 0, ok = 0, reset = 0, active = 0, quiet = 1;
    U64 tb = 0, rb = 0;
    unsigned char addr[6];
    for (U32 j = 0; j < 8; j++)
        lanRxPages[j] = 0;
    __outdword(0xcf8, cfg);
    cmd = __inword(0xcfc);
    Hex(log, "BAR2 ", bar);
    Hex(log, "BAR3 ", p->bars[3]);
    CHECK(!(bar & 1) && ((bar & 6) == 0 || (bar & 6) == 4), "MEMORY BAR TYPE");
    if ((bar & 6) == 4)
        base |= (U64)p->bars[3] << 32;
    CHECK(base && !(base & 4095), "BAR ALIGNMENT");
    Hex(log, "MMIO BASE ", base);
    __outword(0xcfc, (unsigned short)((cmd | 2) & ~4u));
    CHECK((__inword(0xcfc) & 6) == 2, "PCI MEMORY DMA OFF");
    CHECK(MapMmioPage(MMIO, base), "MMIO MAP");
    mapped = 1;
    r = (volatile unsigned char *)MMIO;
    U32 tcr = R32(0x40);
    Hex(log, "TX CONFIG ", tcr);
    Hex(log, "MAC VERSION ", tcr & 0x7cf00000u);
    CHECK(tcr != 0xffffffffu && R8(0x37) != 255, "REGISTER ACCESS");
    char mac[] = "MAC 00:00:00:00:00:00";
    unsigned int any = 0, all = 255;
    for (U32 i = 0; i < 6; i++) {
        unsigned char v = R8(i);
        addr[i] = v;
        any |= v;
        all &= v;
        mac[4 + 3 * i] = "0123456789ABCDEF"[v >> 4];
        mac[5 + 3 * i] = "0123456789ABCDEF"[v & 15];
    }
    log(mac);
    CHECK(any && all != 255 && !(R8(0) & 1), "MAC ADDRESS");
    Link(log);
    /* Reset only the selected NIC. DMA remains disabled throughout. */
    reset = 1;
    W8(0x37, 0x10);
    U32 i;
    for (i = 0; i < 10000000u; i++) {
        if (!(R8(0x37) & 0x10))
            break;
        _mm_pause();
    }
    CHECK(i < 10000000u && R8(0x37) != 255, "CONTROLLER RESET");
    CHECK(!(R8(0x37) & 0x0c), "TX RX STOPPED");
    tx = AllocatePhysicalPage();
    rx = AllocatePhysicalPage();
    CHECK(tx && rx, "DMA RING PAGES");
    for (i = 0; i < 1024; i++) {
        ((volatile U32 *)tx)[i] = 0;
        ((volatile U32 *)rx)[i] = 0;
    }
    /* 16 descriptors, no OWN bits; no buffers handed to hardware. */
    ((volatile U32 *)tx)[60] = 0x40000000u;
    ((volatile U32 *)rx)[60] = 0x40000000u;
    _mm_mfence();
    W32(0x20, (U32)tx);
    W32(0x24, (U32)(tx >> 32));
    W32(0xe4, (U32)rx);
    W32(0xe8, (U32)(rx >> 32));
    CHECK(R32(0x20) == (U32)tx && R32(0x24) == (U32)(tx >> 32), "TX RING REGISTER");
    CHECK(R32(0xe4) == (U32)rx && R32(0xe8) == (U32)(rx >> 32), "RX RING REGISTER");
    /* One descriptor per ring, one page per DMA buffer. Internal MAC
       loopback: no external peer or IP configuration required. */
    tb = AllocatePhysicalPage();
    rb = AllocatePhysicalPage();
    CHECK(tb && rb, "PACKET DMA PAGES");
    volatile U32 *td = (volatile U32 *)tx, *rd = (volatile U32 *)rx;
    volatile unsigned char *out = (volatile unsigned char *)tb, *in = (volatile unsigned char *)rb;
    for (i = 0; i < 4096; i++) {
        out[i] = 0;
        in[i] = 0;
    }
    for (i = 0; i < 6; i++) {
        out[i] = addr[i];
        out[i + 6] = addr[i];
    }
    out[12] = 0x88;
    out[13] = 0xb5;
    for (i = 14; i < 60; i++)
        out[i] = (unsigned char)(i ^ 0x5a);
    td[60] = 0;
    rd[60] = 0;
    td[1] = 0;
    td[2] = (U32)tb;
    td[3] = (U32)(tb >> 32);
    td[0] = 0x40000000u;
    rd[1] = 0;
    rd[2] = (U32)rb;
    rd[3] = (U32)(rb >> 32);
    rd[0] = 0xc0000800u;
    for (i = 0; i < 8; i++)
        lanRxPages[i] = 0;
    if (run) {
        lanRxPages[0] = rb;
        for (i = 1; i < 8; i++) {
            lanRxPages[i] = AllocatePhysicalPage();
            CHECK(lanRxPages[i], "RX BUFFER PAGE");
        }
        for (i = 0; i < 16; i++) {
            U64 a = lanRxPages[i / 2] + (i % 2) * 2048;
            rd[i * 4 + 1] = 0;
            rd[i * 4 + 2] = (U32)a;
            rd[i * 4 + 3] = (U32)(a >> 32);
            rd[i * 4] = 0x80000800u | (i == 15 ? 0x40000000u : 0);
        }
        lanRxIndex = 0;
    }
    W32(0x38, 0);           /* RTL8125 interrupt mask */
    W32(0x3c, 0xffffffffu); /* interrupt status W1C */
    W16(0xda, 2048);        /* maximum RX size */
    W8(0xec, 0x3f);         /* maximum TX packet size */
    W32(0x44, 0x0000e70eu); /* accept own/broadcast/multicast, DMA burst */
    W32(0x40, 0x03000700u | (run ? 0 : 0x00060000u)); /* MAC internal loopback, IFG, DMA burst */
    CHECK((R32(0x40) & 0x00060000u) == (run ? 0 : 0x00060000u), "MAC LOOPBACK MODE");
    _mm_mfence();
    __outdword(0xcf8, cfg);
    __outword(0xcfc, (unsigned short)(cmd | 6 | 0x400));
    active = 1;
    CHECK((__inword(0xcfc) & 6) == 6, "PCI BUS MASTER");
    W8(0x37, 0x0c);
    CHECK((R8(0x37) & 0x0c) == 0x0c, "TX RX ENABLED");
    if (run) {
        NetLink link = {{0}, emit, pollFrame};
        for (i = 0; i < 6; i++)
            link.mac[i] = addr[i];
        lanTX = td;
        lanRX = rd;
        lanOut = out;
        report("RTL8125 / EXTERNAL POLLING");
        /* Allow PHY startup after controller reset, including when IRQs are off. */
        U64 tick = TimerTicks, cycles = __rdtsc();
        while (!(R8(0x6c) & 2) && TimerTicks - tick < 300 && __rdtsc() - cycles < 9000000000ULL)
            _mm_pause();
        if (!(R8(0x6c) & 2))
            report("LINK DOWN");
        else
            ok = run(&link, report);
        goto end;
    }
    td[0] = 0xf000003cu;
    _mm_mfence();
    W16(0x90, 1); /* RTL8125 TxPoll */
    for (i = 0; i < 100000000u; i++) {
        if (!(td[0] & 0x80000000u))
            break;
        _mm_pause();
    }
    Hex(log, "TX DESCRIPTOR ", td[0]);
    CHECK(i < 100000000u, "TX DMA COMPLETE");
    for (i = 0; i < 100000000u; i++) {
        if (!(rd[0] & 0x80000000u))
            break;
        _mm_pause();
    }
    Hex(log, "RX DESCRIPTOR ", rd[0]);
    CHECK(i < 100000000u, "RX DMA COMPLETE");
    _mm_mfence();
    CHECK((rd[0] & 0x30000000u) == 0x30000000u && !(rd[0] & 0x00200000u) &&
              ((rd[0] & 0x3fffu) == 64 || (rd[0] & 0x3fffu) == 60),
          "RX FRAME STATUS LENGTH");
    for (i = 0; i < 60; i++)
        if (in[i] != out[i])
            break;
    CHECK(i == 60, "PACKET DATA COMPARISON");
    ok = 1;
end:
    if (active) {
        W8(0x37, 0);
        W8(0x37, 0x10);
        for (i = 0; i < 10000000u; i++) {
            if (!(R8(0x37) & 0x10))
                break;
            _mm_pause();
        }
        quiet = i < 10000000u && !(R8(0x37) & 0x0c);
        __outdword(0xcf8, cfg);
        __outword(0xcfc, (unsigned short)((cmd | 2) & ~4u));
        quiet = quiet && !(__inword(0xcfc) & 4);
        if (!quiet) {
            log("FAIL DMA STOP - PAGES RESERVED");
            ok = 0;
        }
    }
    if (reset && mapped && quiet) {
        W8(0x37, 0);
        W32(0x20, 0);
        W32(0x24, 0);
        W32(0xe4, 0);
        W32(0xe8, 0);
    }
    __outdword(0xcf8, cfg);
    __outword(0xcfc, (unsigned short)(reset ? (cmd & ~4u) : cmd));
    if (quiet) {
        if (tx)
            FreePhysicalPage(tx);
        if (rx)
            FreePhysicalPage(rx);
        if (tb)
            FreePhysicalPage(tb);
        if (rb)
            FreePhysicalPage(rb);
        if (run)
            for (i = 1; i < 8; i++)
                if (lanRxPages[i])
                    FreePhysicalPage(lanRxPages[i]);
    }
    if (mapped)
        UnmapPage(MMIO);
    __outdword(0xcf8, saved);
    if (run) {
        if (!quiet)
            report("DMA STOP FAILED - PAGES RESERVED");
        if (!active)
            report("RTL8125 INIT FAILED");
        return ok;
    }
    log(ok ? "NETWORK LOOPBACK TEST PASSED" : "NETWORK LOOPBACK TEST FAILED");
    log("EXTERNAL LAN NOT TESTED");
    return ok;
}
