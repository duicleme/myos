#include "virtual_memory.h"
#include "physical_memory.h"
#include <intrin.h>

#define FRAME 0x000ffffffffff000ULL
#define RW_PRESENT 3ULL
typedef VmmAddress Address;
static volatile Address *PageTable;

// Single CPU, 4-level paging. UEFI identity mappings remain in use.
// Only PML4 slot 256 belongs to this manager. Reserve four PMM pages.
int InitializeVirtualMemory(void)
{
    Address pages[4];
    unsigned int n = 0;
    if (PageTable || (__readcr4() & (1ULL << 12)))
        return 0;
    Address cr3 = __readcr3();
    volatile Address *old = (volatile Address *)(cr3 & FRAME);
    if (old[256] & 1)
        return 0;

    for (; n < 4; ++n) {
        pages[n] = AllocatePhysicalPage();
        if (!pages[n]) {
            while (n)
                FreePhysicalPage(pages[--n]);
            return 0;
        }
        volatile Address *table = (volatile Address *)pages[n];
        for (unsigned int i = 0; i < 512; ++i)
            table[i] = n ? 0 : old[i];
    }
    ((volatile Address *)pages[0])[256] = pages[1] | RW_PRESENT;
    ((volatile Address *)pages[1])[0] = pages[2] | RW_PRESENT;
    ((volatile Address *)pages[2])[0] = pages[3] | RW_PRESENT;
    __writecr3(pages[0] | (cr3 & 4095));
    PageTable = (volatile Address *)pages[3];
    return 1;
}

static volatile Address *Entry(Address va)
{
    if (!PageTable || va < VMM_BASE || va >= VMM_BASE + VMM_SIZE)
        return 0;
    return PageTable + ((va - VMM_BASE) >> 12);
}

// Caller owns the allocated RAM frame and must free it after unmapping.
int MapPage(Address va, Address pa)
{
    volatile Address *pte = Entry(va);
    if (!pte || (va & 4095) || !pa || (pa & ~FRAME) || (*pte & 1))
        return 0;
    *pte = pa | RW_PRESENT;
    __invlpg((void *)va);
    return 1;
}

Address TranslateAddress(Address va)
{
    volatile Address *pte = Entry(va);
    if (!pte || !(*pte & 1))
        return 0;
    return (*pte & FRAME) | (va & 4095);
}

Address UnmapPage(Address va)
{
    volatile Address *pte = Entry(va);
    if (!pte || (va & 4095) || !(*pte & 1))
        return 0;
    Address pa = *pte & FRAME;
    *pte = 0;
    __invlpg((void *)va);
    return pa;
}

int TestVirtualMemory(void)
{
    Address before = FreePhysicalPageCount();
    Address pa = AllocatePhysicalPage();
    if (!pa)
        return 0;
    volatile Address *physical = (volatile Address *)pa;
    volatile Address *alias = (volatile Address *)VMM_BASE;
    int ok = MapPage(VMM_BASE, pa);
    if (ok) {
        physical[0] = 0x11223344;
        alias[511] = 0xabcdef12;
        ok = alias[0] == 0x11223344 && physical[511] == 0xabcdef12 &&
             TranslateAddress(VMM_BASE + 4095) == pa + 4095 && !MapPage(VMM_BASE, pa) &&
             !MapPage(VMM_BASE + 1, pa) && !MapPage(VMM_BASE + VMM_SIZE, pa);
        if (UnmapPage(VMM_BASE) != pa)
            return 0;
    }
    return FreePhysicalPage(pa) && ok && !TranslateAddress(VMM_BASE) && !UnmapPage(VMM_BASE) &&
           FreePhysicalPageCount() == before;
}

/* Dedicated uncached MMIO alias; caller reserves the virtual range. */
int MapMmioPage(Address va, Address pa)
{
    volatile Address *pte = Entry(va);
    if (!pte || (va & 4095) || !pa || (pa & ~FRAME) || (*pte & 1))
        return 0;
    *pte = pa | RW_PRESENT | 0x18ULL;
    __invlpg((void *)va);
    return 1;
}

/* Private PDEs 1..6 in the kernel's existing high mapping. BSP only. */
static Address scanTables[6];
static unsigned scanCount;
static volatile Address *scanDir;

void UnmapScanout(void)
{
    while (scanCount) {
        unsigned n = --scanCount;
        scanDir[n + 1] = 0;
        for (unsigned j = 0; j < 512; j++)
            __invlpg((void *)(VMM_BASE + ((n + 1ULL) << 21) + 4096ULL * j));
        FreePhysicalPage(scanTables[n]);
    }
}

Address MapScanout(Address pa, unsigned pages)
{
    if (!PageTable || scanCount || !pages || pages > 3072 || !pa || (pa & ~FRAME) ||
        pa > FRAME - (pages - 1) * 4096ULL)
        return 0;
    volatile Address *root = (volatile Address *)(__readcr3() & FRAME);
    if (!(root[256] & 1))
        return 0;
    volatile Address *pdpt = (volatile Address *)(root[256] & FRAME);
    if ((pdpt[0] & 129) != 1)
        return 0;
    scanDir = (volatile Address *)(pdpt[0] & FRAME);
    if ((scanDir[0] & FRAME) != (Address)PageTable)
        return 0;
    for (unsigned n = 0; n * 512 < pages; n++) {
        Address page = scanDir[n + 1] ? 0 : AllocatePhysicalPage();
        if (!page) {
            UnmapScanout();
            return 0;
        }
        volatile Address *pt = (volatile Address *)page;
        for (unsigned j = 0; j < 512; j++) {
            unsigned i = n * 512 + j;
            pt[j] = i < pages ? ((pa + 4096ULL * i) | 0x1bULL) : 0;
        }
        scanTables[n] = page;
        scanDir[n + 1] = page | RW_PRESENT;
        scanCount++;
    }
    return VMM_BASE + 0x200000ULL;
}
