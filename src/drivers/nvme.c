#include "nvme.h"
#include "cpu.h"
#include "fat32.h"
#include "physical_memory.h"
#include "virtual_memory.h"
#include "shell.h"
#include <intrin.h>
typedef unsigned int U32;
typedef unsigned long long U64;
#define MMIO (VMM_BASE + 0x100000ULL)
#define DEPTH 2u
static volatile unsigned char *reg;
static U32 stride, timeout;

// Controller-owned pages remain pinned until the controller confirms shutdown.
enum { ADMIN_SQ, ADMIN_CQ, IO_SQ, IO_CQ, IDENTIFY_PAGE, IO_DATA, VERIFY_DATA, DMA_PAGE_COUNT };

static U64 pages[DMA_PAGE_COUNT];
static U32 mapped;
static NvmeLog report;

typedef struct {
    volatile U32 *sq, *cq;
    U32 tail, head, phase, id;
} Queue;

static Queue admin, io;

static U32 ReadReg32(U32 off)
{
    return *(volatile U32 *)(reg + off);
}

static void WriteReg32(U32 off, U32 v)
{
    *(volatile U32 *)(reg + off) = v;
}

static void WriteReg64(U32 off, U64 v)
{
    WriteReg32(off, (U32)v);
    WriteReg32(off + 4, (U32)(v >> 32));
}

static void ClearDmaPage(U64 p)
{
    volatile U32 *v = (volatile U32 *)p;
    for (U32 i = 0; i < 1024; i++)
        v[i] = 0;
}

static int WaitReady(U32 expected)
{
    U64 start = ReadTimerSeconds();
    for (U32 i = 0; i < 500000000u; i++) {
        U32 s = ReadReg32(0x1c);
        if (s == 0xffffffffu)
            return 0;
        if ((s & 1) == expected)
            return 1;
        if (expected && (s & 2))
            return 0;
        if (ReadTimerSeconds() - start >= timeout)
            return 0;
        _mm_pause();
    }
    return 0;
}

static int SubmitBlocks(Queue *q, U32 op, U32 ns, U64 prp, U32 d10, U32 d11, U32 nlb)
{
    volatile U32 *s = q->sq + 16 * q->tail;
    for (U32 i = 0; i < 16; i++)
        s[i] = 0;
    s[0] = op | (1u << 16);
    s[1] = ns;
    s[6] = (U32)prp;
    s[7] = (U32)(prp >> 32);
    s[10] = d10;
    s[11] = d11;
    s[12] = nlb;
    _mm_mfence();
    q->tail = (q->tail + 1) % DEPTH;
    WriteReg32(0x1000 + 2 * q->id * stride, q->tail);
    volatile U32 *c = q->cq + 4 * q->head;
    U64 start = ReadTimerSeconds();
    for (U32 i = 0; i < 500000000u; i++) {
        U32 status = c[3];
        if (((status >> 16) & 1) == q->phase) {
            _mm_mfence();
            U32 sqid = c[2] >> 16;
            q->head = (q->head + 1) % DEPTH;
            if (!q->head)
                q->phase ^= 1;
            WriteReg32(0x1000 + (2 * q->id + 1) * stride, q->head);
            if ((status & 0xfffeffffu) != 1u || sqid != q->id) {
                LogHex(report, "CQ STATUS ", status);
                return 0;
            }
            return 1;
        }
        if ((ReadReg32(0x1c) & 2) || ReadTimerSeconds() - start >= timeout)
            break;
        _mm_pause();
    }
    report("FAIL COMMAND TIMEOUT OR CFS");
    return 0;
}

static U32 fsns, fsbytes;
static U64 fscount;

static int Submit(Queue *q, U32 op, U32 ns, U64 prp, U32 d10, U32 d11)
{
    return SubmitBlocks(q, op, ns, prp, d10, d11, 0);
}

static int ReadRun(U64 lba, unsigned char *out, U32 count)
{
    if (fsbytes != 512 || !count || count > 8 || lba >= fscount || count > fscount - lba)
        return 0;
    if (!SubmitBlocks(&io, 2, fsns, pages[IO_DATA], (U32)lba, (U32)(lba >> 32), count - 1))
        return 0;
    __movsb(out, (const unsigned char *)pages[IO_DATA], count * 512u);
    return 1;
}

static int ReadSector(U64 lba, unsigned char *out)
{
    if (lba >= fscount)
        return 0;
    if (!Submit(&io, 2, fsns, pages[IO_DATA], (U32)lba, (U32)(lba >> 32)))
        return 0;
    for (U32 i = 0; i < fsbytes; i++)
        out[i] = ((volatile unsigned char *)pages[IO_DATA])[i];
    return 1;
}

static int WriteSector(U64 lba, const unsigned char *in)
{
    if (lba >= fscount)
        return 0;
    for (U32 i = 0; i < fsbytes; i++)
        ((volatile unsigned char *)pages[IO_DATA])[i] = in[i];
    if (!Submit(&io, 1, fsns, pages[IO_DATA], (U32)lba, (U32)(lba >> 32)))
        return 0;
    return Submit(&io, 0, fsns, 0, 0, 0); /* flush namespace */
}

/* Return 1 for FORMAT + YES, 2 for MOUNT, 0 for ESC. */
static int CommandInput(int confirm)
{
    static const char keys[] = "??1234567890??\b?QWERTYUIOP??\r?ASDFGHJKL?????ZXCVBNM?????? ";
    char input[7] = {0};
    U32 n = 0;
    int extended = 0, enterDown = 0;
    for (;;) {
        char line[] = "COMMAND > ______";
        for (U32 i = 0; i < n; i++)
            line[10 + i] = input[i];
        report(line);
        for (;;) {
            unsigned char k = ConsoleScan();
            if (k == 0xe0) {
                extended = 1;
                continue;
            }
            if (extended) {
                extended = 0;
                continue;
            }
            if (k == 0x9c) {
                enterDown = 0;
                continue;
            }
            if (k & 0x80)
                continue;
            if (k == 1)
                return 0;
            if (k == 0x1c) {
                if (enterDown)
                    continue;
                enterDown = 1;
                if (confirm && n == 3 && input[0] == 'Y' && input[1] == 'E' && input[2] == 'S')
                    return 1;
                if (!confirm && n == 6 && input[0] == 'F' && input[1] == 'O' && input[2] == 'R' &&
                    input[3] == 'M' && input[4] == 'A' && input[5] == 'T')
                    return 1;
                if (!confirm && n == 5 && input[0] == 'M' && input[1] == 'O' && input[2] == 'U' &&
                    input[3] == 'N' && input[4] == 'T')
                    return 2;
                n = 0;
                break;
            }
            if (k == 0x0e) {
                if (n)
                    n--;
                break;
            }
            if (k < sizeof(keys) - 1 && keys[k] >= 'A' && keys[k] <= 'Z') {
                if (n < 6)
                    input[n++] = keys[k];
                else
                    n = 0;
                break;
            }
        }
    }
}

static char model[47];

static void DescribeDisk(void)
{
    report(model);
    LogHex(report, "NAMESPACE ", fsns);
    LogHex(report, "CAPACITY BYTES ", fscount * fsbytes);
}

static int ConfirmFormat(int existing, int supported)
{
    int choice;
    report("14 FAT32 DRIVER 1.6.0 MENU");
    DescribeDisk();
    report(existing ? "EXISTING FAT32 DETECTED" : "FAT32 NOT FOUND OR UNSUPPORTED");
    report(supported ? "FORMAT: CREATE NEW FAT32" : "FORMAT UNAVAILABLE: SIZE OR SECTOR");
    report("MOUNT: TEST FILE READ WRITE / ESC: SKIP");
    report("WARNING: FORMAT DESTROYS EXISTING DATA");
    if (!ConsoleBeginInput(report)) {
        report("KEYBOARD UNAVAILABLE - HALTED");
        HaltCpu();
    }
    choice = CommandInput(0);
    if (choice == 1 && supported) {
        report("14 FAT32 FINAL CONFIRMATION 1.6.0");
        DescribeDisk();
        report("WARNING: ALL PARTITIONS WILL BE LOST");
        report("TYPE YES THEN ENTER - ESC CANCEL");
        choice = CommandInput(1);
    } else if (choice == 1)
        choice = 0;
    ConsoleEndInput();
    return choice;
}

static void PauseFatResult(void)
{
    report("PRESS ESC TO CONTINUE");
    if (ConsoleBeginInput(report)) {
        while (ConsoleScan() != 1) {
        }
    } else {
        report("KEYBOARD UNAVAILABLE - HALTED");
        HaltCpu();
    }
    ConsoleEndInput();
}

// Decode printable ASCII once. Keep the displayed model for the format prompt.
static void IdentifyText(char *out, const char *label, U32 offset, U32 length)
{
    const volatile unsigned char *src =
        (const volatile unsigned char *)pages[IDENTIFY_PAGE] + offset;
    while (*label)
        *out++ = *label++;
    for (U32 i = 0; i < length; i++) {
        unsigned char c = src[i];
        *out++ = (c >= 32 && c <= 126) ? (char)c : ' ';
    }
    *out = 0;
}

#define CHECK(x, msg)                                                                              \
    do {                                                                                           \
        if (!(x)) {                                                                                \
            report("FAIL " msg);                                                                   \
            goto end;                                                                              \
        }                                                                                          \
        report("OK " msg);                                                                         \
    } while (0)

int NvmeTest(const PciDevice *p, NvmeLog log)
{
    U32 cfg, saved, cmd = 0, touched = 0, owned = 0;
    int ok = 0;
    U64 base, cap, nsze;
    U32 ns, fmt, shift;
    volatile unsigned char *data;
    report = log;
    if (!p) {
        report("FAIL NO NVME DEVICE");
        return 0;
    }
    report("OK NVME DEVICE FOUND");
    if ((p->bars[0] & 1) || ((p->bars[0] & 6) != 0 && (p->bars[0] & 6) != 4)) {
        report("FAIL BAR TYPE");
        return 0;
    }
    base = (p->bars[0] & ~15u);
    if ((p->bars[0] & 6) == 4)
        base |= (U64)p->bars[1] << 32;
    if (!base || (base & 4095)) {
        report("FAIL BAR ALIGNMENT");
        return 0;
    }
    LogHex(report, "MMIO BASE ", base);
    saved = __indword(0xcf8);
    cfg = 0x80000004u | (p->bus << 16) | (p->device << 11) | (p->function << 8);
    __outdword(0xcf8, cfg);
    cmd = __inword(0xcfc);
    __outword(0xcfc, (unsigned short)(cmd | 2));
    touched = 1;
    StartPeriodicTimer();
    EnableCpuInterrupts();
    timeout = 10;
    CHECK(MapMmioPage(MMIO, base), "MMIO REGISTER MAP");
    mapped = 1;
    reg = (volatile unsigned char *)MMIO;
    cap = (U64)ReadReg32(0) | ((U64)ReadReg32(4) << 32);
    LogHex(report, "CAP ", cap);
    LogHex(report, "VERSION ", ReadReg32(8));
    CHECK(cap != ~0ULL && (cap & 0xffff) >= 1 && (cap & (1ULL << 37)) && ((cap >> 48) & 15) == 0,
          "CAPABILITY");
    stride = 4u << ((cap >> 32) & 15);
    timeout = (U32)((cap >> 24) & 255) / 2 + 2;
    U32 needed = (0x1000 + 3 * stride) / 4096 + 1;
    CHECK(needed <= 256, "DOORBELL RANGE");
    while (mapped < needed) {
        if (!MapMmioPage(MMIO + 4096ULL * mapped, base + 4096ULL * mapped)) {
            report("FAIL DOORBELL MAP");
            goto end;
        }
        mapped++;
    }
    WriteReg32(0x14, ReadReg32(0x14) & ~1u);
    owned = 1;
    CHECK(WaitReady(0), "CONTROLLER DISABLED");
    for (U32 i = 0; i < DMA_PAGE_COUNT; i++) {
        pages[i] = AllocatePhysicalPage();
        if (!pages[i]) {
            report("FAIL DMA ALLOCATION");
            goto end;
        }
        ClearDmaPage(pages[i]);
    }
    report("OK DMA PAGES");
    __outdword(0xcf8, cfg);
    __outword(0xcfc, (unsigned short)(cmd | 6));
    CHECK((__inword(0xcfc) & 6) == 6, "PCI BUS MASTER");
    admin.sq = (volatile U32 *)pages[ADMIN_SQ];
    admin.cq = (volatile U32 *)pages[ADMIN_CQ];
    admin.phase = 1;
    io.sq = (volatile U32 *)pages[IO_SQ];
    io.cq = (volatile U32 *)pages[IO_CQ];
    io.phase = 1;
    io.id = 1;
    WriteReg32(0x0c, 0xffffffffu);
    WriteReg32(0x24, 0x00010001u);
    WriteReg64(0x28, pages[ADMIN_SQ]);
    WriteReg64(0x30, pages[ADMIN_CQ]);
    WriteReg32(0x14, 0x00460001u);
    CHECK(WaitReady(1), "CONTROLLER READY");
    CHECK(Submit(&admin, 6, 0, pages[IDENTIFY_PAGE], 1, 0), "IDENTIFY CONTROLLER");
    char field[64];
    IdentifyText(model, "MODEL ", 24, 40);
    report(model);
    IdentifyText(field, "SERIAL ", 4, 20);
    report(field);
    IdentifyText(field, "FW ", 64, 8);
    report(field);

    ClearDmaPage(pages[IDENTIFY_PAGE]);
    CHECK(Submit(&admin, 6, 0, pages[IDENTIFY_PAGE], 2, 0), "ACTIVE NAMESPACE LIST");
    ns = *(volatile U32 *)pages[IDENTIFY_PAGE];
    CHECK(ns != 0 && ns != 0xffffffffu, "NAMESPACE FOUND");
    LogHex(report, "NSID ", ns);
    ClearDmaPage(pages[IDENTIFY_PAGE]);
    CHECK(Submit(&admin, 6, ns, pages[IDENTIFY_PAGE], 0, 0), "IDENTIFY NAMESPACE");
    data = (volatile unsigned char *)pages[IDENTIFY_PAGE];
    nsze = *(volatile U64 *)data;
    fmt = data[26] & 15;
    shift = data[128 + 4 * fmt + 2];
    CHECK(nsze && !(data[26] & 0x70) && shift >= 9 && shift <= 12 && !data[128 + 4 * fmt] &&
              !data[129 + 4 * fmt] && !(data[29] & 7),
          "LBA FORMAT");
    LogHex(report, "LBA COUNT ", nsze);
    LogHex(report, "LBA BYTES ", 1ULL << shift);
    CHECK(Submit(&admin, 9, 0, 0, 7, 0), "SET IO QUEUE COUNT");
    CHECK(Submit(&admin, 5, 0, pages[IO_CQ], 0x00010001u, 1), "CREATE IO CQ");
    CHECK(Submit(&admin, 1, 0, pages[IO_SQ], 0x00010001u, 0x00010001u), "CREATE IO SQ");
    CHECK(Submit(&io, 2, ns, pages[IO_DATA], 0, 0), "READ LBA 0");
    for (U32 i = 0; i < (1u << shift); i++)
        ((volatile unsigned char *)pages[VERIFY_DATA])[i] =
            (unsigned char)~((volatile unsigned char *)pages[IO_DATA])[i];
    CHECK(Submit(&io, 2, ns, pages[VERIFY_DATA], 0, 0), "REPEAT READ LBA 0");
    for (U32 i = 0; i < (1u << shift); i++)
        if (((volatile unsigned char *)pages[IO_DATA])[i] !=
            ((volatile unsigned char *)pages[VERIFY_DATA])[i]) {
            report("FAIL DATA COMPARISON");
            goto end;
        }
    report("OK DATA COMPARISON");
    ok = 1;
    fsns = ns;
    fsbytes = 1u << shift;
    fscount = nsze;
    {
        int existing = Fat32Probe(ReadSector, fsbytes, nsze, report);
        int choice =
            ConfirmFormat(existing, fsbytes == 512 && nsze > 72082 && nsze <= 0xffffffffULL);
        if (choice == 1) {
            report("14 FAT32 FORMAT IN PROGRESS");
            if (Fat32FormatDisk(ReadSector, WriteSector, fsbytes, nsze, report))
                report(Fat32Probe(ReadSector, fsbytes, nsze, report) ? "FAT32 TEST PASSED"
                                                                     : "FAIL REMOUNT");
            else
                report("FORMAT FAILED");
        } else if (choice == 2) {
            report(Fat32WriteTest(ReadSector, WriteSector, fsbytes, nsze, report)
                       ? "FAT32 READ WRITE TEST PASSED"
                       : "FAIL MOUNT OR RW TEST");
        } else {
            report("14 FAT32 SKIPPED");
            report("NO DATA WRITTEN");
        }
    }
    PauseFatResult();
    if (!FatShellMount(ReadSector, WriteSector, fsbytes, nsze))
        report("NO SUPPORTED FAT32 - NETWORK SHELL AVAILABLE");
    else
        FatSetBulk(ReadSector, ReadRun);
    // Keep the I/O queues alive until the foreground shell exits.
    RunBootShellOnce(log);
end:
    if (owned) {
        WriteReg32(0x14, ReadReg32(0x14) & ~1u);
        if (!WaitReady(0)) {
            report("FAIL STOP - DMA PAGES RETAINED");
            ok = 0;
            goto finish;
        }
    }
    if (touched) {
        __outdword(0xcf8, cfg);
        __outword(0xcfc, (unsigned short)(owned ? (cmd & ~4u) : cmd));
    }
    for (U32 i = 0; i < DMA_PAGE_COUNT; i++)
        if (pages[i])
            FreePhysicalPage(pages[i]);
finish:
    if (owned && !ok) {
        __outdword(0xcf8, cfg);
        __outword(0xcfc, (unsigned short)(cmd & ~4u));
    }
    while (mapped)
        UnmapPage(MMIO + 4096ULL * --mapped);
    __outdword(0xcf8, saved);
    DisableCpuInterrupts();
    StopPeriodicTimer();
    report(ok ? "NVME SSD DRIVER TEST PASSED" : "NVME SSD DRIVER TEST FAILED");
    return ok;
}
