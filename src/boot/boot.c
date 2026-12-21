#include "tls.h"
/* Minimal UEFI definitions for the MSVC x64 target. */
#include "kernel.h"
#include "smp.h"
#include <string.h>

typedef unsigned long long EFI_STATUS;
typedef unsigned long long UINTN;
typedef unsigned short CHAR16;
typedef void *EFI_HANDLE;

#define EFI_ERROR(n) (0x8000000000000000ull | (n))
#define EFI_INVALID_PARAMETER EFI_ERROR(2)
#define EFI_UNSUPPORTED EFI_ERROR(3)
#define EFI_BUFFER_TOO_SMALL EFI_ERROR(5)

typedef struct {
    unsigned int Data1;
    unsigned short Data2, Data3;
    unsigned char Data4[8];
} EFI_GUID;

typedef struct {
    unsigned long long Signature;
    unsigned int Revision, HeaderSize, CRC32, Reserved;
} EFI_TABLE_HEADER;

typedef struct EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL;

struct EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL {
    void *Reset;
    EFI_STATUS (*OutputString)(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *, CHAR16 *);
};

typedef struct {
    EFI_TABLE_HEADER Hdr;
    void *before[2];
    EFI_STATUS (*pages)(unsigned, unsigned, UINTN, UINTN *);
    void *freePages;
    EFI_STATUS (*GetMemoryMap)(UINTN *, void *, UINTN *, UINTN *, unsigned int *);
    EFI_STATUS (*AllocatePool)(unsigned int, UINTN, void **);
    EFI_STATUS (*FreePool)(void *);
    void *BeforeExitBootServices[19];
    EFI_STATUS (*ExitBootServices)(EFI_HANDLE, UINTN);
    void *BeforeLocateProtocol[10];
    EFI_STATUS (*LocateProtocol)(EFI_GUID *, void *, void **);
} EFI_BOOT_SERVICES;

typedef struct {
    EFI_TABLE_HEADER Hdr;
    CHAR16 *FirmwareVendor;
    unsigned int FirmwareRevision;
    EFI_HANDLE ConsoleInHandle;
    void *ConIn;
    EFI_HANDLE ConsoleOutHandle;
    EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *ConOut;
    EFI_HANDLE StandardErrorHandle;
    void *StdErr;
    void *RuntimeServices;
    EFI_BOOT_SERVICES *BootServices;
    UINTN tables;

    struct {
        EFI_GUID guid;
        void *ptr;
    } *config;
} EFI_SYSTEM_TABLE;

typedef struct {
    unsigned int Version, Width, Height, PixelFormat;
    unsigned int PixelMasks[4];
    unsigned int PixelsPerScanLine;
} GOP_MODE_INFO;

typedef struct {
    unsigned int MaxMode, Mode;
    GOP_MODE_INFO *Info;
    UINTN SizeOfInfo, FrameBufferBase, FrameBufferSize;
} GOP_MODE;

typedef struct GOP GOP;

struct GOP {
    EFI_STATUS (*QueryMode)(GOP *, unsigned, UINTN *, GOP_MODE_INFO **);
    EFI_STATUS (*SetMode)(GOP *, unsigned);
    void *Blt;
    GOP_MODE *Mode;
};

static EFI_STATUS CaptureMode(GOP *g, Framebuffer *fb)
{
    GOP_MODE *mode = g->Mode;
    if (!mode || !mode->Info || mode->SizeOfInfo < sizeof(GOP_MODE_INFO))
        return EFI_UNSUPPORTED;

    GOP_MODE_INFO *info = mode->Info;
    if (!mode->FrameBufferBase || info->PixelFormat > 2 || info->Width < 320 || info->Height < 80 ||
        info->PixelsPerScanLine < info->Width ||
        (UINTN)info->PixelsPerScanLine * info->Height > mode->FrameBufferSize / 4)
        return EFI_UNSUPPORTED;

    fb->pixels = (volatile unsigned int *)mode->FrameBufferBase;
    fb->size = mode->FrameBufferSize;
    fb->width = info->Width;
    fb->height = info->Height;
    fb->stride = info->PixelsPerScanLine;
    /* GOP lists channels in memory byte order. */
    fb->redMask = info->PixelFormat == 0 ? 0x000000ffu : 0x00ff0000u;
    fb->greenMask = 0x0000ff00u;
    fb->blueMask = info->PixelFormat == 0 ? 0x00ff0000u : 0x000000ffu;
    if (info->PixelFormat == 2) {
        fb->redMask = info->PixelMasks[0];
        fb->greenMask = info->PixelMasks[1];
        fb->blueMask = info->PixelMasks[2];
    }
    return 0;
}

/* Prefer a larger landscape mode up to Full HD before ExitBootServices. */
static EFI_STATUS SelectDisplay(EFI_BOOT_SERVICES *bs, GOP *g, Framebuffer *fb)
{
    if (!g || !g->Mode)
        return EFI_UNSUPPORTED;
    EFI_STATUS initial = CaptureMode(g, fb);
    unsigned original = g->Mode->Mode, count = g->Mode->MaxMode;
    UINTN lower = initial ? 0 : (UINTN)fb->width * fb->height;
    UINTN upper = 1920ULL * 1080 + 1;
    if (!g->QueryMode || !g->SetMode || lower >= upper - 1)
        return initial;
    while (upper > lower + 1) {
        UINTN best = lower;
        unsigned choice = original;
        for (unsigned i = 0; i < count; i++) {
            GOP_MODE_INFO *p = 0;
            UINTN bytes = 0;
            if (i == original || g->QueryMode(g, i, &bytes, &p) || !p)
                continue;
            if (bytes >= sizeof(*p) && p->PixelFormat <= 1 && p->Width >= 640 && p->Height >= 480 &&
                p->Width >= p->Height && p->Width <= 1920 && p->Height <= 1080 &&
                p->PixelsPerScanLine >= p->Width) {
                UINTN area = (UINTN)p->Width * p->Height;
                if (area > best && area < upper) {
                    best = area;
                    choice = i;
                }
            }
            bs->FreePool(p);
        }
        if (choice == original)
            break;
        if (!g->SetMode(g, choice) && !CaptureMode(g, fb))
            return 0;
        if (!g->Mode || g->Mode->Mode != original || CaptureMode(g, fb))
            g->SetMode(g, original);
        upper = best;
    }
    return CaptureMode(g, fb);
}

static EFI_STATUS ReadFramebuffer(EFI_BOOT_SERVICES *services, Framebuffer *fb)
{
    EFI_GUID gopGuid = {
        0x9042a9de, 0x23dc, 0x4a38, {0x96, 0xfb, 0x7a, 0xde, 0xd0, 0x80, 0x51, 0x6a}};
    void *protocol = 0;
    EFI_STATUS status = services->LocateProtocol(&gopGuid, 0, &protocol);
    if (status != 0)
        return status;

    return SelectDisplay(services, (GOP *)protocol, fb);
}

static EFI_STATUS ExitFirmware(EFI_HANDLE image, EFI_SYSTEM_TABLE *table, const Framebuffer *fb)
{
    EFI_BOOT_SERVICES *services = table->BootServices;
    UINTN capacity = 0, key = 0, descriptorSize = 0;
    unsigned int descriptorVersion = 0;
    void *map = 0;
    int exitAttempted = 0;
    EFI_GUID acpi = {0x8868e871, 0xe4f1, 0x11d3, {0xbc, 0x22, 0, 0x80, 0xc7, 0x3c, 0x88, 0x81}};
    EFI_GUID old = {0xeb9d2d30, 0x2d88, 0x11d3, {0x9a, 0x16, 0, 0x90, 0x27, 0x3f, 0xc1, 0x4d}};
    void *root = 0;
    for (UINTN i = 0; i < table->tables; i++) {
        if (!memcmp(&table->config[i].guid, &acpi, 16)) {
            root = table->config[i].ptr;
            break;
        }
        if (!memcmp(&table->config[i].guid, &old, 16))
            root = table->config[i].ptr;
    }
    UINTN low = 0x9ffff;
    if (root) {
        if (services->pages(1, 1, 2, &low))
            low = 0;
        SmpFirmware(root, low);
    }

    for (;;) {
        UINTN size = capacity;
        EFI_STATUS status =
            services->GetMemoryMap(&size, map, &key, &descriptorSize, &descriptorVersion);

        if (status == EFI_BUFFER_TOO_SMALL) {
            if (map)
                services->FreePool(map);
            capacity = size + 8 * descriptorSize;
            /* 2 is EfiLoaderData. Allocation can change the memory map. */
            status = services->AllocatePool(2, capacity, &map);
            if (status == 0)
                continue;
            map = 0;
        }

        if (status == 0) {
            const BootMemoryMap handoff = {map, size, descriptorSize, descriptorVersion};
            exitAttempted = 1;
            status = services->ExitBootServices(image, key);
            if (status == 0)
                KernelMain(fb, &handoff);
            if (status == EFI_INVALID_PARAMETER)
                continue;
        }

        if (exitAttempted)
            KernelBootError(fb);

        if (map)
            services->FreePool(map);
        return status;
    }
}

EFI_STATUS EfiMain(EFI_HANDLE image, EFI_SYSTEM_TABLE *table)
{

    TlsClock(table->RuntimeServices);
    static CHAR16 noFramebuffer[] = L"Cannot use the graphics framebuffer.\r\n";
    static CHAR16 noMemoryMap[] = L"Cannot get the UEFI memory map.\r\n";
    Framebuffer fb;
    EFI_STATUS status = ReadFramebuffer(table->BootServices, &fb);

    if (status != 0) {
        if (table->ConOut)
            table->ConOut->OutputString(table->ConOut, noFramebuffer);
        return status;
    }

    status = ExitFirmware(image, table, &fb);
    if (table->ConOut)
        table->ConOut->OutputString(table->ConOut, noMemoryMap);
    return status;
}
