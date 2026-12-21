#include "boot_display.h"
#include "font.h"
#include "wm.h"
#include "player.h"
#include "gpu.h"
#include <intrin.h>
#include "graphics.h"
#include "shell.h"
#include "desktop.h"
#include "myos_text.h"
#include "nvme.h"
#include "pci.h"
#include "mouse.h"
#include "keyboard.h"
#include "kernel_heap.h"
#include "virtual_memory.h"
#include "cpu.h"
#include "kernel.h"
#include "smp.h"
#include "physical_memory.h"

#ifndef _M_X64
#error This kernel requires the MSVC x64 target.
#endif

void FillRect(const Framebuffer *fb, unsigned int x, unsigned int y, unsigned int width,
              unsigned int height, unsigned int color)
{
    if (x >= fb->width || y >= fb->height)
        return;
    if (width > fb->width - x)
        width = fb->width - x;
    if (height > fb->height - y)
        height = fb->height - y;
    for (unsigned int row = 0; row < height; ++row) {
        volatile unsigned int *line = fb->pixels + (unsigned long long)(y + row) * fb->stride + x;
        for (unsigned int column = 0; column < width; ++column)
            line[column] = color;
    }
}

void DrawText(const Framebuffer *fb, const char *message, unsigned x, unsigned y, unsigned scale,
              unsigned color, unsigned maxColumns)
{
    FontStyle style = {scale, color, 0, 0};
    FontText(fb, (int)x, (int)y, message, maxColumns, style);
}

typedef struct {
    unsigned int x, y, scale;
} TextPosition;

enum { TimerDigits = 10, TimerLimitSeconds = 20 };

unsigned UiScale(const Framebuffer *f, unsigned base)
{
    if (f->width >= 2160 && f->height >= 1440)
        return 4;
    if (f->width >= 1620 && f->height >= 900)
        return 3;
    return base;
}

static char DisplaySize[] = "VIDEO 0000 X 0000";

const char *BootDisplaySize(void)
{
    return DisplaySize;
}

static void SetDisplaySize(const Framebuffer *f)
{
    unsigned w = f->width, h = f->height;
    for (int i = 3; i >= 0; i--) {
        DisplaySize[6 + i] = (char)('0' + w % 10);
        DisplaySize[13 + i] = (char)('0' + h % 10);
        w /= 10;
        h /= 10;
    }
}

static void DrawStatusList(const Framebuffer *fb, const char *const *rows, unsigned int count,
                           unsigned int accentRgb, TextPosition *lastRow)
{
    const unsigned int scale = UiScale(fb, fb->height >= 330 && fb->width >= 376 ? 2 : 1);
    const unsigned int padding = scale >= 2 ? 6 * scale : 4;
    const unsigned int rowHeight = fb->height < 98 ? 7 : 9 * scale;
    const unsigned int markerSpace = 8 * scale;
    unsigned int maxLength = 0;

    /* Keep the first rows visible even at the minimum supported resolution. */
    const unsigned int maxRows = (fb->height - 2 * padding) / rowHeight;
    if (count > maxRows)
        count = maxRows;
    const unsigned int maxColumns = (fb->width - 2 * padding - markerSpace) / (6 * scale);

    for (unsigned int i = 0; i < count; ++i) {
        unsigned int length = 0;
        while (length < maxColumns && rows[i][length])
            ++length;
        if (length > maxLength)
            maxLength = length;
    }

    const unsigned int panelWidth = 2 * padding + markerSpace + maxLength * 6 * scale;
    const unsigned int panelHeight = 2 * padding + count * rowHeight;
    const unsigned int panelX = (fb->width - panelWidth) / 2;
    const unsigned int panelY = (fb->height - panelHeight) / 2;
    const unsigned int accent = GfxRGB(fb, accentRgb);
    const unsigned int text = GfxRGB(fb, 0xdcecf5);
    if (lastRow) {
        lastRow->x = panelX + padding + markerSpace;
        lastRow->y = panelY + padding + (count - 1) * rowHeight;
        lastRow->scale = scale;
    }

    FillRect(fb, 0, 0, fb->width, fb->height, GfxRGB(fb, 0x080f1d));
    FillRect(fb, panelX, panelY, panelWidth, panelHeight, GfxRGB(fb, 0x345069));
    FillRect(fb, panelX + 1, panelY + 1, panelWidth - 2, panelHeight - 2, GfxRGB(fb, 0x15283d));
    FillRect(fb, panelX, panelY, scale, panelHeight, accent);

    for (unsigned int i = 0; i < count; ++i) {
        const unsigned int rowY = panelY + padding + i * rowHeight;
        FillRect(fb, panelX + padding, rowY + 2 * scale, 3 * scale, 3 * scale, accent);
        DrawText(fb, rows[i], panelX + padding + markerSpace, rowY, scale,
                 i + 1 == count ? accent : text, maxColumns);
    }
}

static void RunTimerCounter(const Framebuffer *fb, const TextPosition *position, char *text)
{
    const unsigned int background = GfxRGB(fb, 0x15283d);
    const unsigned int accent = GfxRGB(fb, 0x76f0d7);
    const unsigned int scale = position->scale;
    unsigned long long previous = 0;

    unsigned long long videoBegin = __rdtsc();
    StartPeriodicTimer();
    for (;;) {
        WaitForNextTimerTick();
        unsigned long long seconds = ReadTimerSeconds();
        if (seconds >= TimerLimitSeconds)
            seconds = TimerLimitSeconds;
        if (seconds == previous)
            continue;

        unsigned int first = TimerDigits;
        unsigned long long value = seconds;
        do {
            text[--first] = (char)('0' + value % 10);
            value /= 10;
        } while (value != 0 && first != 0);

        FillRect(fb, position->x, position->y, TimerDigits * 6 * scale, 7 * scale, background);
        DrawText(fb, text + first, position->x + first * 6 * scale, position->y, scale, accent,
                 TimerDigits - first);
        if (seconds == TimerLimitSeconds) {
            VideoClock((__rdtsc() - videoBegin) / (1000ULL * TimerLimitSeconds));
            StopPeriodicTimer();
            return;
        }
        previous = seconds;
    }
}

static int TestPhysicalPages(void)
{
    const unsigned long long initial = FreePhysicalPageCount();
    const unsigned long long first = AllocatePhysicalPage();
    const unsigned long long second = AllocatePhysicalPage();
    if (!first || !second || first == second || FreePhysicalPageCount() != initial - 2)
        return 0;

    volatile unsigned int *firstPage = (volatile unsigned int *)first;
    volatile unsigned int *secondPage = (volatile unsigned int *)second;
    firstPage[0] = 0x12345678;
    secondPage[PhysicalPageSize / sizeof(*secondPage) - 1] = 0x87654321;
    if (firstPage[0] != 0x12345678 ||
        secondPage[PhysicalPageSize / sizeof(*secondPage) - 1] != 0x87654321 ||
        FreePhysicalPage(first + 1) || FreePhysicalPage(0) || !FreePhysicalPage(first) ||
        FreePhysicalPage(first))
        return 0;

    const unsigned long long reused = AllocatePhysicalPage();
    return reused == first && FreePhysicalPage(reused) && FreePhysicalPage(second) &&
           FreePhysicalPageCount() == initial;
}

static const Framebuffer *KernelFramebuffer;

const Framebuffer *BootFramebuffer(void)
{
    return KernelFramebuffer;
}

static void RunMouseTest(const Framebuffer *fb, const char *line)
{
    const char *rows[] = {line, "KEYBOARD TEST PASSED", "PS2 MOUSE READY",
                          "MOVE MOUSE THEN LEFT CLICK"};
    if (!InitializeMouse()) {
        rows[2] = "PS2 MOUSE FAILED";
        rows[3] = "CHECK PS2 CONNECTION";
        DrawStatusList(fb, rows, 4, 0xffa48e, 0);
        return;
    }
    DrawStatusList(fb, rows, 4, 0x76f0d7, 0);
    int x = (int)(fb->width / 4), y = (int)(fb->height / 4);
    unsigned white = GfxRGB(fb, 0xffffff);
    ShowCursor(fb, x, y, white);
    for (;;) {
        MouseEvent e = ReadMouse();
        if (e.left)
            break;
        int nx = x + e.dx, ny = y + e.dy;
        if (nx < 0)
            nx = 0;
        if (ny < 0)
            ny = 0;
        if ((unsigned)nx >= fb->width)
            nx = (int)fb->width - 1;
        if ((unsigned)ny >= fb->height)
            ny = (int)fb->height - 1;
        if (nx == x && ny == y)
            continue;
        HideCursor(fb);
        x = nx;
        y = ny;
        ShowCursor(fb, x, y, white);
    }
    HideCursor(fb);
    StopMouse();
    rows[3] = "MOUSE TEST PASSED";
    DrawStatusList(fb, rows, 4, 0x76f0d7, 0);
}

/* Save a bounded inventory; counts include devices beyond display capacity. */
#define PCI_LIMIT 512u
static PciDevice PciInventory[PCI_LIMIT];
static unsigned int PciStored, NvmeCount, XhciCount, ExpressCount;

static void CollectPci(const PciDevice *p, void *context)
{
    (void)context;
    if (PciStored < PCI_LIMIT)
        PciInventory[PciStored++] = *p;
    if (p->isPcie)
        ++ExpressCount;
    if (p->classCode == 1 && p->subclass == 8 && p->interfaceCode == 2)
        ++NvmeCount;
    if (p->classCode == 12 && p->subclass == 3 && p->interfaceCode == 0x30)
        ++XhciCount;
}

static void Hex(char *out, unsigned int value, unsigned int digits)
{
    static const char h[] = "0123456789ABCDEF";
    while (digits) {
        out[--digits] = h[value & 15u];
        value >>= 4;
    }
}

static void RunPciTest(const Framebuffer *fb)
{
    const char *scan[] = {"12 PCI PCIE SEARCH", "SCANNING PCI BUS"};
    DrawStatusList(fb, scan, 2, 0x76f0d7, 0);
    unsigned int total = PciEnumerate(CollectPci, 0);
    char summary[] = "TOTAL 00000 PCIE 00000";
    char storage[] = "NVME 00000 XHCI 00000";
    /* All counts on this screen are hexadecimal. */
    Hex(summary + 6, total, 5);
    Hex(summary + 17, ExpressCount, 5);
    Hex(storage + 5, NvmeCount, 5);
    Hex(storage + 16, XhciCount, 5);
    unsigned int scale = UiScale(fb, fb->height >= 330 && fb->width >= 600 ? 2u : 1u);
    unsigned int rh = 9 * scale, cols = fb->width / (6 * scale);
    unsigned int perPage = (fb->height / rh - 6) / 2;
    if (!perPage)
        perPage = 1;
    unsigned int start = 0;
    int keyboard = InitializeKeyboard();
    for (;;) {
        unsigned int bg = GfxRGB(fb, 0x080f1d), ink = GfxRGB(fb, 0xdcecf5);
        unsigned int accent = GfxRGB(fb, 0x76f0d7);
        FillRect(fb, 0, 0, fb->width, fb->height, bg);
        DrawText(fb, "12 PCI PCIE SEARCH", 0, 0, scale, accent, cols);
        DrawText(fb, summary, 0, rh, scale, ink, cols);
        DrawText(fb, storage, 0, 2 * rh, scale, ink, cols);
        DrawText(fb, "BUS DEV F VID  DID  CLASS  TYPE", 0, 3 * rh, scale, accent, cols);
        unsigned int i = start;
        for (; i < PciStored && i - start < perPage; ++i) {
            const PciDevice *p = &PciInventory[i];
            char row[] = "00  00  0 0000 0000 000000        ";
            Hex(row, p->bus, 2);
            Hex(row + 4, p->device, 2);
            Hex(row + 8, p->function, 1);
            Hex(row + 10, p->vendor, 4);
            Hex(row + 15, p->id, 4);
            Hex(row + 20, (p->classCode << 16) | (p->subclass << 8) | p->interfaceCode, 6);
            const char *name = PciClassName(p);
            for (unsigned int j = 0; name[j] && j < 7; ++j)
                row[27 + j] = name[j];
            unsigned int y = (4 + 2 * (i - start)) * rh;
            DrawText(fb, row, 0, y, scale, p->isPcie ? accent : ink, cols);
            char bar[] = "BAR0 00000000 BAR1 00000000";
            Hex(bar + 5, p->bars[0], 8);
            Hex(bar + 19, p->bars[1], 8);
            DrawText(fb, bar, 0, y + rh, scale, ink, cols);
        }
        DrawText(fb,
                 total > PciStored ? "INVENTORY TRUNCATED"
                 : total           ? "PCI SCAN COMPLETE HEX"
                                   : "NO PCI DEVICES FOUND",
                 0, fb->height - 2 * rh, scale, accent, cols);
        DrawText(fb,
                 keyboard ? (i < PciStored ? "ENTER NEXT PAGE" : "ENTER NVME TEST")
                          : "KEYBOARD UNAVAILABLE",
                 0, fb->height - rh, scale, ink, cols);
        if (!keyboard)
            return;
        while (ReadKeyboardChar() != '\r') {
        }
        if (i >= PciStored) {
            StopKeyboard();
            return;
        }
        start = i;
    }
}

static unsigned int consoleRow;

static void BootConsoleLog(const char *s)
{
    const Framebuffer *fb = KernelFramebuffer;
    unsigned int scale = UiScale(fb, fb->height >= 650 && fb->width >= 700 ? 2u : 1u);
    unsigned int rh = 9 * scale, bg = GfxRGB(fb, 0x080f1d);
    if (TextStartsWith(s, "30 NETWORK DRIVER") || TextStartsWith(s, "17 SHELL") ||
        TextStartsWith(s, "14 FAT32")) {
        FillRect(fb, 0, 0, fb->width, fb->height, bg);
        consoleRow = 0;
    }
    if (TextStartsWith(s, "COMMAND >")) {
        FillRect(fb, 0, 9 * rh, fb->width, rh, bg);
        DrawText(fb, s, 0, 9 * rh, scale, GfxRGB(fb, 0xdcecf5), fb->width / (6 * scale));
        consoleRow = 10;
        return;
    }
    if (TextStartsWith(s, "SHELL >")) {
        FillRect(fb, 0, (fb->height / rh - 1) * rh, fb->width, rh, bg);
        DrawText(fb, s, 0, (fb->height / rh - 1) * rh, scale, GfxRGB(fb, 0xdcecf5),
                 fb->width / (6 * scale));
        return;
    }
    if (consoleRow >= fb->height / rh - 1) {
        unsigned int rows = fb->height / rh - 1;
        for (unsigned int y = 0; y < (rows - 1) * rh; y++)
            for (unsigned int x = 0; x < fb->width; x++)
                fb->pixels[(unsigned long long)y * fb->stride + x] =
                    fb->pixels[(unsigned long long)(y + rh) * fb->stride + x];
        consoleRow = rows - 1;
        FillRect(fb, 0, consoleRow * rh, fb->width, rh, bg);
    }
    DrawText(fb, s, 0, consoleRow++ * rh, scale, GfxRGB(fb, s[0] == 'F' ? 0xffa48e : 0x76f0d7),
             fb->width / (6 * scale));
}

static void RunNvmeTest(const Framebuffer *fb)
{
    const PciDevice *p = 0;
    for (unsigned int i = 0; i < PciStored; i++)
        if (PciInventory[i].classCode == 1 && PciInventory[i].subclass == 8 &&
            PciInventory[i].interfaceCode == 2) {
            p = &PciInventory[i];
            break;
        }
    FillRect(fb, 0, 0, fb->width, fb->height, GfxRGB(fb, 0x080f1d));
    BootConsoleLog("13 NVME SSD DRIVER - FORMAT OPTIONAL");
    NvmeTest(p, BootConsoleLog);
    RunBootShellOnce(BootConsoleLog);
    BootConsoleLog("TEST COMPLETE - HALTED");
}

void KernelMain(const Framebuffer *fb, const BootMemoryMap *map)
{
    static char timerRow[] = "PIT IRQ0 RECEIVED          0";
    static const char *rows[17] = {
        "UEFI EXITED", "64-BIT KERNEL ENTERED", DisplaySize, "GDT LOADED",
        "IDT LOADED",  "INT3 TEST PASSED",      timerRow,
    };
    unsigned int count = 7;
    KernelFramebuffer = fb;
    SetDisplaySize(fb);
    DrawStatusList(fb, rows, count - 4, 0x76f0d7, 0);

    {
        const char *diag[] = {"UEFI EXITED", "64-BIT KERNEL ENTERED",
                              DisplaySize,   "GDT START",
                              "IDT START",   "TSS START"};
        DrawStatusList(fb, diag, 4, 0x76f0d7, 0);
        LoadGdt();
        diag[3] = "GDT LOADED";
        DrawStatusList(fb, diag, 5, 0x76f0d7, 0);
        InitializeIdt();
        diag[4] = "IDT LOADED";
        DrawStatusList(fb, diag, 6, 0x76f0d7, 0);
        LoadTaskRegister();
        diag[5] = "TSS LOADED";
        DrawStatusList(fb, diag, 6, 0x76f0d7, 0);
    }
    DrawStatusList(fb, rows, count - 2, 0x76f0d7, 0);
    if (!VerifyBreakpointHandler()) {
        static const char *const error[] = {"INT3 TEST FAILED"};
        DrawStatusList(fb, error, sizeof(error) / sizeof(error[0]), 0xffa48e, 0);
        HaltCpu();
    }

    DrawStatusList(fb, rows, count - 1, 0x76f0d7, 0);
    if (!VerifyTimerIrq()) {
        rows[count - 1] = "PIT IRQ0 TIMEOUT";
        DrawStatusList(fb, rows, count, 0xffa48e, 0);
        HaltCpu();
    }
    TextPosition counter;
    DrawStatusList(fb, rows, count, 0x76f0d7, &counter);
    counter.x += (sizeof(timerRow) - 1 - TimerDigits) * 6 * counter.scale;
    RunTimerCounter(fb, &counter, timerRow + sizeof(timerRow) - 1 - TimerDigits);

    if (!InitializePhysicalMemory(map, fb)) {
        rows[count++] = "PHYSICAL MEMORY FAILED";
        DrawStatusList(fb, rows, count, 0xffa48e, 0);
        HaltCpu();
    }

    rows[count++] = "PHYSICAL MEMORY READY";
    if (!TestPhysicalPages()) {
        rows[count++] = "PAGE TEST FAILED";
        DrawStatusList(fb, rows, count, 0xffa48e, 0);
        HaltCpu();
    }

    char freeRam[] = "FREE RAM            MIB";
    unsigned long long mib = FreePhysicalPageCount() / (1024 * 1024 / PhysicalPageSize);
    unsigned int digit = sizeof(freeRam) - sizeof(" MIB");
    do {
        freeRam[--digit] = (char)('0' + mib % 10);
        mib /= 10;
    } while (mib != 0);

    rows[count++] = freeRam;
    rows[count++] = "PAGE TEST PASSED";
    if (!InitializeVirtualMemory()) {
        rows[count++] = "VIRTUAL MEMORY FAILED";
        DrawStatusList(fb, rows, count, 0xffa48e, 0);
        HaltCpu();
    }
    SmpInit();
    rows[count++] = "VIRTUAL MEMORY READY";
    if (!TestVirtualMemory()) {
        rows[count++] = "MAPPING TEST FAILED";
        DrawStatusList(fb, rows, count, 0xffa48e, 0);
        HaltCpu();
    }
    GpuInit(fb); /* GOP registration only; no PCI or MMIO access. */
    rows[count++] = "MAPPING TEST PASSED";
    if (!InitializeKernelHeap()) {
        rows[count++] = "KERNEL HEAP FAILED";
        DrawStatusList(fb, rows, count, 0xffa48e, 0);
        HaltCpu();
    }
    rows[count++] = "KERNEL HEAP READY 256 KIB";
    if (!TestKernelHeap()) {
        rows[count++] = "HEAP TEST FAILED";
        DrawStatusList(fb, rows, count, 0xffa48e, 0);
        HaltCpu();
    }
    rows[count++] = "HEAP TEST PASSED";
    DrawStatusList(fb, rows, count, 0x76f0d7, 0);
    if (!InitializeKeyboard()) {
        const char *error[] = {"PS2 KEYBOARD FAILED", "CHECK PS2 CONNECTION"};
        DrawStatusList(fb, error, 2, 0xffa48e, 0);
        HaltCpu();
    }
    // Keep the prompt visible even on very small displays.
    if (fb->height < 177)
        count = 0;
    rows[count++] = "PS2 KEYBOARD READY";
    rows[count++] = "TYPE TEXT THEN PRESS ENTER";
    // Reserve all 28 cells once so the centered panel never shifts.
    static char line[29] = "INPUT   _                   ";
    unsigned int length = 8;
    rows[count++] = line;
    TextPosition input;
    DrawStatusList(fb, rows, count, 0x76f0d7, &input);
    const unsigned int cell = 6 * input.scale;
    const unsigned int bg = GfxRGB(fb, 0x15283d);
    const unsigned int ink = GfxRGB(fb, 0x76f0d7);
    for (;;) {
        char key = ReadKeyboardChar();
        if (key == '\r')
            break;
        unsigned int changed = length;
        if (key == '\b') {
            if (length == 8)
                continue;
            changed = --length;
        } else {
            if (length >= sizeof(line) - 2)
                continue;
            line[length++] = key;
        }
        line[length] = '_';
        line[length + 1] = 0;
        // Only the edited cell and its neighbouring cursor cell change.
        unsigned int x = input.x + changed * cell;
        FillRect(fb, x, input.y, 2 * cell, 7 * input.scale, bg);
        DrawText(fb, line + changed, x, input.y, input.scale, ink, 2);
    }
    StopKeyboard();
    line[length] = 0;
    // Replace the prompt and input with the final two rows in place.
    unsigned int y = input.y - (fb->height < 98 ? 7 : 9 * input.scale);
    FillRect(fb, input.x, y, 28 * cell, input.y - y + 7 * input.scale, bg);
    DrawText(fb, line, input.x, y, input.scale, GfxRGB(fb, 0xdcecf5), 28);
    DrawText(fb, "KEYBOARD TEST PASSED", input.x, input.y, input.scale, ink, 28);
    RunMouseTest(fb, line);
    RunPciTest(fb);
    RunNvmeTest(fb);
    HaltCpu();
}

void KernelTrap(unsigned int vector)
{
    static const char hex[] = "0123456789ABCDEF";
    char message[] = "VECTOR 00";
    const char *const rows[] = {"CPU EXCEPTION", message};
    message[7] = hex[(vector >> 4) & 15];
    message[8] = hex[vector & 15];
    if (KernelFramebuffer)
        DrawStatusList(KernelFramebuffer, rows, sizeof(rows) / sizeof(rows[0]), 0xffa48e, 0);
    HaltCpu();
}

void KernelBootError(const Framebuffer *fb)
{
    static const char *const rows[] = {"EXIT ERROR"};
    DrawStatusList(fb, rows, sizeof(rows) / sizeof(rows[0]), 0xffa48e, 0);
    HaltCpu();
}

int VideoDesktop(void)
{
    int ok = RunDesktop(KernelFramebuffer, DESKTOP_VIDEO);
    BootConsoleLog(SHELL_BANNER);
    return ok;
}

int StartDesktop(void)
{
    return RunDesktop(KernelFramebuffer, DESKTOP_X);
}

int FtpTest(void)
{
    return RunDesktop(KernelFramebuffer, DESKTOP_FTP);
}

int TerminalTest(void)
{
    return RunDesktop(KernelFramebuffer, DESKTOP_TERMINAL);
}

int EditorTest(void)
{
    return RunDesktop(KernelFramebuffer, DESKTOP_EDITOR);
}

int FilesTest(void)
{
    return RunDesktop(KernelFramebuffer, DESKTOP_FILES);
}

int WmTest(void)
{
    return RunDesktop(KernelFramebuffer, DESKTOP_DEMOS);
}
