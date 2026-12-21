#include "smp.h"
#include "virtual_memory.h"
#include "cpu.h"
#include <intrin.h>
#include <string.h>
typedef unsigned char B;
typedef unsigned U;
typedef unsigned long long Q;
#define MAXCPU 8
#define LAP (VMM_BASE + 0x1e0000)
#define IO (LAP + 4096)
#define REG(o) (*(volatile U *)(LAP + (o)))
#define IOR(o) (*(volatile U *)(IO + (o)))
static B ids[MAXCPU], *low;
static U nids, ncpu = 1, ioaddr, baseGsi, pit, flags, ioOk, madt, ioPins;
static Q lapaddr;
static const char *state = "SINGLE CPU";
static __declspec(align(16)) B stacks[MAXCPU][65536];

typedef struct {
    volatile long online, busy;
    U id;
    CoreJob job;
    volatile Q ticks, start;
    Q last;
    volatile U result;
} Core;

static Core cores[MAXCPU];
static Q epoch, idle, waiting;
static U percent[MAXCPU];

static int valid(const B *p, U n)
{
    if (!p || n < 20 || n > 1048576)
        return 0;
    U sum = 0;
    while (n--)
        sum += *p++;
    return !(sum & 255);
}

static U u32(const B *p)
{
    U x;
    memcpy(&x, p, 4);
    return x;
}

static Q u64(const B *p)
{
    Q x;
    memcpy(&x, p, 8);
    return x;
}

static void add(U id)
{
    if (id >= 255 || nids == MAXCPU)
        return;
    for (U i = 0; i < nids; i++)
        if (ids[i] == id)
            return;
    ids[nids++] = (B)id;
}

void SmpFirmware(void *ptr, Q page)
{
    const B *r = ptr;
    low = (B *)page;
    if (!valid(r, 20) || memcmp(r, "RSD PTR ", 8))
        return;
    int ext = r[15] >= 2 && u32(r + 20) >= 36 && valid(r, u32(r + 20)) && u64(r + 24);
    const B *t = (const B *)(ext ? u64(r + 24) : (Q)u32(r + 16));
    if (!t || memcmp(t, ext ? "XSDT" : "RSDT", 4))
        return;
    U len = u32(t + 4), step = ext ? 8 : 4;
    if (len < 36 || !valid(t, len))
        return;
    for (U off = 36; off + step <= len; off += step) {
        const B *p = (const B *)(ext ? u64(t + off) : (Q)u32(t + off));
        if (!p || memcmp(p, "APIC", 4))
            continue;
        U size = u32(p + 4);
        if (size < 44 || !valid(p, size))
            return;
        lapaddr = u32(p + 36);
        for (U j = 44; j < size;) {
            const B *a = p + j;
            if (size - j < 2 || a[1] < 2 || a[1] > size - j)
                return;
            if (!a[0] && a[1] >= 8 && (u32(a + 4) & 1))
                add(a[3]);
            if (a[0] == 9 && a[1] >= 16 && (u32(a + 8) & 1))
                add(u32(a + 4));
            if (a[0] == 1 && a[1] >= 12 && (!ioaddr || u32(a + 8) < baseGsi)) {
                ioaddr = u32(a + 4);
                baseGsi = u32(a + 8);
            }
            if (a[0] == 2 && a[1] >= 10 && !a[2] && !a[3]) {
                pit = u32(a + 4);
                flags = a[8];
            }
            if (a[0] == 5 && a[1] >= 12)
                lapaddr = u64(a + 4);
            j += a[1];
        }
        madt = 1;
        return;
    }
}

extern volatile Q TimerTicks;
extern U WaitForTimerIrq(void);
volatile U *TimerEoi;

static U ioRead(U i)
{
    IOR(0) = i;
    return IOR(16);
}

static void ioWrite(U i, U v)
{
    IOR(0) = i;
    IOR(16) = v;
}

/* Temporarily route PIT through the MADT override. Restore firmware routing
   so legacy mouse, keyboard and thread IRQ paths can keep using the PIC. */
static void checkIo(U bsp)
{
    if (!ioaddr || !MapMmioPage(IO, ioaddr))
        return;
    U ver = ioRead(1);
    if (ver == ~0u)
        return;
    ioPins = 1 + ((ver >> 16) & 255);
    if (pit < baseGsi || pit - baseGsi >= ioPins || ioPins > 120)
        return;
    U reg = 16 + 2 * (pit - baseGsi), orig = ioRead(reg), hi = ioRead(reg + 1);
    if (!(orig & 65536))
        return;
    B mask = __inbyte(0x21);
    __outbyte(0x21, 255);
    __outbyte(0x43, 0x34);
    __outbyte(0x40, 0x9c);
    __outbyte(0x40, 0x2e);
    TimerEoi = (volatile U *)(LAP + 0xb0);
    TimerTicks = 0;
    ioWrite(reg + 1, bsp << 24);
    ioWrite(reg, 32 | ((flags & 3) == 3 ? 8192 : 0) | ((flags & 12) == 12 ? 32768 : 0));
    ioOk = WaitForTimerIrq() != 0;
    ioWrite(reg, 65536);
    ioWrite(reg + 1, hi);
    ioWrite(reg, orig);
    TimerEoi = 0;
    __outbyte(0x21, mask);
}

extern void ApWait(void);
extern void ApLoad(void);

/* Audio worker sleeps between DMA checks, using its own LAPIC one-shot. */
void SmpNap(U i)
{
    Core *c = cores + i;
    c->ticks += __rdtsc() - c->start;
    c->start = 0;
    REG(0x3e0) = 3;
    REG(0x320) = 241;
    REG(0x380) = 4096;
    ApWait();
    REG(0x320) = 65536;
    REG(0x380) = 0;
    c->start = __rdtsc();
}

static void apMain(U i)
{
    Core *c = &cores[i];
    ApLoad();
    REG(0x80) = 0;
    REG(0xf0) = 0x1ff;
    REG(0x320) = REG(0x350) = REG(0x360) = 65536;
    if ((REG(32) >> 24) != c->id)
        for (;;)
            __halt();
    _InterlockedExchange(&c->online, 1);
    for (;;) {
        if (c->busy == 1) {
            __writecr3(__readcr3());
            c->start = __rdtsc();
            c->job(i);
            c->ticks += __rdtsc() - c->start;
            c->start = 0;
            _InterlockedExchange(&c->busy, 0);
        } else
            ApWait();
    }
}

static int ready(void)
{
    Q t = __rdtsc();
    while (REG(0x300) & 4096) {
        if (__rdtsc() - t > 100000000)
            return 0;
        _mm_pause();
    }
    return 1;
}

static int send(U id, U value)
{
    if (!ready())
        return 0;
    REG(0x310) = id << 24;
    REG(0x300) = value;
    return ready();
}

static void waitCycles(Q n)
{
    Q t = __rdtsc();
    while (__rdtsc() - t < n)
        _mm_pause();
}

static void trampoline(void)
{
    /* SIPI real mode: DS=CS, LGDT, PAE+SSE, CR3, EFER.LME, paging,
       32-bit far offset to 64-bit CS. Low second page mirrors PML4. */
    static const B code[] = {0xfa, 0xfc, 0x8c, 0xc8, 0x8e, 0xd8, 0x66, 0x0f, 0x01, 0x16, 0,
                             1,    0x66, 0xa1, 0x08, 1,    0x0f, 0x22, 0xe0, 0x66, 0xa1, 0x0c,
                             1,    0x0f, 0x22, 0xd8, 0x66, 0xb9, 0x80, 0,    0,    0xc0, 0x0f,
                             0x32, 0x66, 0x0b, 0x06, 0x10, 1,    0x0f, 0x30, 0x0f, 0x20, 0xc0,
                             0x66, 0x83, 0xe0, 0xf3, 0x66, 0x0d, 0x23, 0,    1,    0x80, 0x0f,
                             0x22, 0xc0, 0x66, 0xea, 0,    0,    0,    0,    8,    0};
    static const B code64[] = {0x66, 0xb8, 16,   0,    0x8e, 0xd8, 0x8e, 0xc0, 0x8e, 0xd0, 0x48,
                               0xbc, 0,    0,    0,    0,    0,    0,    0,    0,    0xb9, 0,
                               0,    0,    0,    0x48, 0xb8, 0,    0,    0,    0,    0,    0,
                               0,    0,    0xff, 0xd0, 0xfa, 0xf4, 0xeb, 0xfc};
    memset(low, 0, 4096);
    memcpy(low, code, sizeof(code));
    memcpy(low + 128, code64, sizeof(code64));
    *(U *)(low + sizeof(code) - 6) = (U)(Q)low + 128;
    *(Q *)(low + 128 + 27) = (Q)apMain;
    low[256] = 23;
    *(U *)(low + 258) = (U)(Q)low + 288;
    *(U *)(low + 264) = 0x620;
    *(U *)(low + 268) = (U)(Q)low + 4096;
    *(U *)(low + 272) = 0x100 | ((U)__readmsr(0xc0000080) & 0x800);
    *(Q *)(low + 296) = 0x00af9b000000ffffULL;
    *(Q *)(low + 304) = 0x00cf93000000ffffULL;
    memcpy(low + 4096, (void *)(__readcr3() & ~4095ULL), 4096);
}

void SmpInit(void)
{
    epoch = __rdtsc();
    if (!madt || !nids) {
        state = "MADT UNAVAILABLE";
        return;
    }
    Q msr = __readmsr(0x1b);
    if ((msr & 0xc00) != 0x800 || (msr & ~4095ULL) != lapaddr || !MapMmioPage(LAP, lapaddr)) {
        state = "XAPIC UNAVAILABLE";
        return;
    }
    U bsp = REG(32) >> 24;
    cores[0].id = bsp;
    REG(0xf0) = (REG(0xf0) & ~255u) | 0x1ff;
    checkIo(bsp);
    if (!low) {
        state = "NO SIPI PAGE";
        return;
    }
    trampoline();
    state = "XAPIC READY";
    for (U j = 0; j < nids && ncpu < MAXCPU; j++) {
        U id = ids[j], i = ncpu;
        if (id == bsp)
            continue;
        cores[i].id = id;
        *(Q *)(low + 140) = (Q)&stacks[i][65536] - 32;
        *(U *)(low + 149) = i;
        _mm_mfence();
        if (!send(id, 0xc500)) {
            state = "INIT FAILED";
            break;
        }
        waitCycles(50000000);
        send(id, 0x8500);
        waitCycles(2000000);
        for (U k = 0; k < 2 && !cores[i].online; k++) {
            send(id, 0x4600 | ((U)(Q)low >> 12));
            waitCycles(2000000);
        }
        Q t = __rdtsc();
        while (!cores[i].online && __rdtsc() - t < 1500000000ULL)
            _mm_pause();
        if (!cores[i].online) {
            state = "AP START TIMEOUT";
            break;
        }
        ncpu++;
    }
}

unsigned SmpCount(void)
{
    return ncpu;
}

unsigned SmpSubmit(CoreJob job)
{
    static U next;
    for (U j = 1; j < ncpu; j++) {
        U i = 1 + next++ % (ncpu - 1);
        Core *c = &cores[i];
        if (_InterlockedCompareExchange(&c->busy, 2, 0))
            continue;
        c->job = job;
        _InterlockedExchange(&c->busy, 1);
        /* Only BSP submits. Publication is irrevocable once visible. */
        send(c->id, 0x40f1);
        return i;
    }
    return 0;
}

int SmpDone(U i)
{
    return i < ncpu && !cores[i].busy;
}

void SmpIdle(int enter)
{
    if (enter) {
        if (!waiting)
            waiting = __rdtsc();
    } else if (waiting) {
        idle += __rdtsc() - waiting;
        waiting = 0;
    }
}

static void num(char **s, U v)
{
    if (v >= 10)
        num(s, v / 10);
    *(*s)++ = (char)('0' + v % 10);
}

static void pair(void (*log)(const char *), const char *name, U a, U b)
{
    char buf[80], *s = buf;
    while (*name)
        *s++ = *name++;
    num(&s, a);
    *s++ = '/';
    num(&s, b);
    *s = 0;
    log(buf);
}

static void bench(U i)
{
    U v = 1;
    for (U k = 0; k < 3000000; k++)
        v = v * 1664525u + 1013904223u;
    cores[i].result = v;
}

static int eq(const char *a, const char *b)
{
    while (*a && *b) {
        char ch = *a++;
        if (ch >= 'a' && ch <= 'z')
            ch -= 32;
        if (ch != *b++)
            return 0;
    }
    return !*a && !*b;
}

static void sample(Q now)
{
    Q span = now - epoch;
    epoch = now;
    for (U i = 0; i < ncpu; i++) {
        Core *c = cores + i;
        Q start = c->start, work = c->ticks;
        if (start && start <= now && start == c->start)
            work += now - start;
        Q delta = work >= c->last ? work - c->last : 0;
        c->last = work;
        if (!i) {
            delta = span > idle ? span - idle : 0;
            idle = 0;
        }
        percent[i] = span && delta < span ? (U)((delta * 100) / span) : 100;
    }
}

int SmpSample(void)
{
    Q now = __rdtsc();
    if (now - epoch < 1500000000ULL)
        return 0;
    if (waiting) {
        idle += now - waiting;
        waiting = now;
    }
    sample(now);
    return 1;
}

U SmpUsage(U i)
{
    return i < ncpu ? percent[i] : 0;
}

int SmpCommand(const char *cmd, void (*log)(const char *))
{
    int test = eq(cmd, "SMPTEST");
    if (!test && !eq(cmd, "SMP") && !eq(cmd, "CPU") && !eq(cmd, "CPUINFO"))
        return 0;
    log(state);
    pair(log, "CPU ONLINE/MADT ", ncpu, nids);
    pair(log, "IOAPIC PINS/PIT GSI ", ioPins, pit);
    log(ioOk ? "IOAPIC PIT PASS - PIC RESTORED" : "LEGACY PIC");
    if (test) {
        U jobs[MAXCPU] = {0};
        for (U i = 1; i < ncpu; i++)
            if (cores[i].busy) {
                log("BUSY - STOP AUDIO FIRST");
                return 1;
            }
        for (U i = 0; i < ncpu; i++)
            cores[i].result = 0;
        for (U i = 1; i < ncpu; i++)
            jobs[i] = SmpSubmit(bench);
        bench(0);
        for (U i = 1; i < ncpu; i++) {
            Q t = __rdtsc();
            while (!SmpDone(jobs[i]) && __rdtsc() - t < 3000000000ULL)
                _mm_pause();
            if (!jobs[i] || !SmpDone(jobs[i]) || cores[i].result != cores[0].result) {
                log("SMP TEST FAILED");
                return 1;
            }
        }
        log(ncpu > 1 ? "SMP TEST PASS" : "SINGLE CORE ONLY");
    }
    sample(__rdtsc());
    for (U i = 0; i < ncpu; i++) {
        Core *c = cores + i;
        U pct = percent[i];
        char buf[64], *s = buf;
        memcpy(s, "CPU ", 4);
        s += 4;
        num(&s, i);
        memcpy(s, " APIC ", 6);
        s += 6;
        num(&s, c->id);
        *s++ = ' ';
        num(&s, pct);
        *s++ = '%';
        *s = 0;
        log(buf);
    }
    return 1;
}
