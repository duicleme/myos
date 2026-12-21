#include "physical_memory.h"

enum { UefiConventionalMemory = 7, UefiMemoryDescriptorVersion = 1 };

typedef struct {
    unsigned int type, padding;
    unsigned long long physicalStart, virtualStart, pages, attributes;
} MemoryDescriptor;

typedef struct PageRange {
    struct PageRange *next;
    unsigned long long start, pages, firstFree;
} PageRange;

static PageRange *Ranges;
static BootMemoryMap savedMap;
static unsigned long long FreePages;

static unsigned char *AllocationBits(PageRange *range)
{
    return (unsigned char *)(range + 1);
}

static void AddRange(unsigned long long start, unsigned long long end)
{
    if (end <= start)
        return;

    const unsigned long long pages = (end - start) / PhysicalPageSize;
    const unsigned long long bitmapBytes = (pages + 7) / 8;
    const unsigned long long metadataPages =
        (sizeof(PageRange) + bitmapBytes + PhysicalPageSize - 1) / PhysicalPageSize;
    if (metadataPages >= pages)
        return;

    /* Keep the header and bitmap in reserved pages at the start of this range. */
    PageRange *range = (PageRange *)start;
    range->next = Ranges;
    range->start = start + metadataPages * PhysicalPageSize;
    range->pages = pages - metadataPages;
    range->firstFree = 0;

    volatile unsigned char *bits = AllocationBits(range);
    for (unsigned long long i = 0; i < (range->pages + 7) / 8; ++i)
        bits[i] = 0;

    Ranges = range;
    FreePages += range->pages;
}

int InitializePhysicalMemory(const BootMemoryMap *map, const Framebuffer *fb)
{
    const unsigned long long maxAddress = ~0ull;
    const unsigned long long pageMask = PhysicalPageSize - 1;
    const unsigned long long lowMemoryEnd = 0x100000;
    const unsigned long long framebufferBase = (unsigned long long)fb->pixels;
    if (!map->entries || map->descriptorVersion != UefiMemoryDescriptorVersion ||
        map->descriptorSize < sizeof(MemoryDescriptor) || map->descriptorSize % 8 ||
        map->size % map->descriptorSize || !fb->size || fb->size > maxAddress - framebufferBase ||
        framebufferBase + fb->size > maxAddress - pageMask)
        return 0;

    const unsigned long long framebufferStart = framebufferBase & ~pageMask;
    const unsigned long long framebufferEnd = (framebufferBase + fb->size + pageMask) & ~pageMask;

    for (unsigned long long offset = 0; offset < map->size; offset += map->descriptorSize) {
        const MemoryDescriptor *descriptor = (const MemoryDescriptor *)(map->entries + offset);
        const unsigned long long reservedAttributes = 0x8000000000023000ull;
        /* Runtime, read-protected, write-protected, and read-only pages stay reserved. */
        if (descriptor->type != UefiConventionalMemory || descriptor->pages == 0 ||
            (descriptor->attributes & reservedAttributes))
            continue;

        unsigned long long start = descriptor->physicalStart;
        if ((start & pageMask) || descriptor->pages > (maxAddress - start) / PhysicalPageSize)
            return 0;
        const unsigned long long end = start + descriptor->pages * PhysicalPageSize;

        if (start < lowMemoryEnd)
            start = lowMemoryEnd;
        if (start < framebufferEnd && end > framebufferStart) {
            AddRange(start, framebufferStart);
            AddRange(framebufferEnd, end);
        } else {
            AddRange(start, end);
        }
    }

    savedMap = *map;
    return FreePages != 0;
}

unsigned long long AllocatePhysicalPage(void)
{
    if (FreePages == 0)
        return 0;

    for (PageRange *range = Ranges; range; range = range->next) {
        unsigned char *bits = AllocationBits(range);
        for (unsigned long long i = range->firstFree; i < range->pages; ++i) {
            const unsigned char mask = (unsigned char)(1u << (i % 8));
            if (bits[i / 8] & mask)
                continue;

            bits[i / 8] |= mask;
            range->firstFree = i + 1;
            --FreePages;
            return range->start + i * PhysicalPageSize;
        }
        range->firstFree = range->pages;
    }
    return 0;
}

int FreePhysicalPage(unsigned long long address)
{
    if (address % PhysicalPageSize)
        return 0;

    for (PageRange *range = Ranges; range; range = range->next) {
        if (address < range->start)
            continue;
        const unsigned long long index = (address - range->start) / PhysicalPageSize;
        if (index >= range->pages)
            continue;

        unsigned char *bits = AllocationBits(range);
        const unsigned char mask = (unsigned char)(1u << (index % 8));
        if (!(bits[index / 8] & mask))
            return 0;

        bits[index / 8] &= (unsigned char)~mask;
        if (index < range->firstFree)
            range->firstFree = index;
        ++FreePages;
        return 1;
    }
    return 0;
}

unsigned long long FreePhysicalPageCount(void)
{
    return FreePages;
}

// Identity-mapped RAM for a linear pixel surface. Do not skip smaller holes.
unsigned long long AllocatePageRun(unsigned count)
{
    if (!count || count > FreePages)
        return 0;
    for (PageRange *r = Ranges; r; r = r->next) {
        unsigned char *bits = AllocationBits(r);
        unsigned run = 0;
        for (unsigned long long i = r->firstFree; i < r->pages; i++) {
            if (bits[i / 8] & (1u << (i % 8))) {
                run = 0;
                continue;
            }
            if (++run < count)
                continue;
            unsigned long long start = i + 1 - count;
            for (unsigned long long j = start; j <= i; j++)
                bits[j / 8] |= (unsigned char)(1u << (j % 8));
            if (start == r->firstFree)
                r->firstFree = i + 1;
            FreePages -= count;
            return r->start + start * PhysicalPageSize;
        }
    }
    return 0;
}

/* Boot descriptors remain in the loader pool, outside the PMM. */
int FirmwareConflict(unsigned long long start, unsigned long long bytes)
{
    if (!savedMap.entries || !bytes || start + bytes < start)
        return 1;
    for (unsigned long long i = 0; i < savedMap.size; i += savedMap.descriptorSize) {
        const MemoryDescriptor *d = (const MemoryDescriptor *)(savedMap.entries + i);
        if (d->pages > (~0ULL - d->physicalStart) / 4096)
            return 1;
        if (d->physicalStart < start + bytes && d->physicalStart + d->pages * 4096 > start &&
            ((d->type != 0 && d->type != 11) || (d->attributes & 0x8000000000023000ULL)))
            return 1;
    }
    return 0;
}
