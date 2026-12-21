#include "kernel_heap.h"
#include "physical_memory.h"
#include "virtual_memory.h"

typedef unsigned long long Size;

// A 16-byte header precedes each aligned payload.
typedef struct Block {
    Size bytes;
    Size used;
} Block;

#define END (VMM_BASE + KERNEL_HEAP_SIZE)
static Block *first;

static Block *Next(Block *b)
{
    Size address = (Size)(b + 1) + b->bytes;
    return address < END ? (Block *)address : 0;
}

// Reserve the first 64 virtual pages for the lifetime of the kernel.
int InitializeKernelHeap(void)
{
    if (first)
        return 0;
    Size va = VMM_BASE;
    for (; va < END; va += PhysicalPageSize) {
        Size pa = AllocatePhysicalPage();
        if (pa && MapPage(va, pa))
            continue;
        if (pa)
            FreePhysicalPage(pa);
        while (va > VMM_BASE) {
            va -= PhysicalPageSize;
            FreePhysicalPage(UnmapPage(va));
        }
        return 0;
    }
    first = (Block *)VMM_BASE;
    first->bytes = KERNEL_HEAP_SIZE - sizeof(Block);
    first->used = 0;
    return 1;
}

// First fit. Split only when a usable payload remains.
void *kmalloc(Size bytes)
{
    if (!bytes || bytes > KERNEL_HEAP_SIZE - sizeof(Block))
        return 0;
    bytes = (bytes + 15) & ~15ULL;
    for (Block *b = first; b; b = Next(b)) {
        if (b->used || b->bytes < bytes)
            continue;
        if (b->bytes - bytes >= sizeof(Block) + 16) {
            Block *tail = (Block *)((Size)(b + 1) + bytes);
            tail->bytes = b->bytes - bytes - sizeof(Block);
            tail->used = 0;
            b->bytes = bytes;
        }
        b->used = 1;
        return b + 1;
    }
    return 0;
}

// Validate by walking known headers, then coalesce both neighbours.
int kfree(void *ptr)
{
    if (!ptr)
        return 1;
    Block *prev = 0;
    for (Block *b = first; b; prev = b, b = Next(b)) {
        if (ptr != (void *)(b + 1))
            continue;
        if (!b->used)
            return 0;
        b->used = 0;
        Block *right = Next(b);
        if (right && !right->used)
            b->bytes += sizeof(Block) + right->bytes;
        if (prev && !prev->used)
            prev->bytes += sizeof(Block) + b->bytes;
        return 1;
    }
    return 0;
}

Size HeapFreeBytes(void)
{
    Size total = 0;
    for (Block *b = first; b; b = Next(b))
        if (!b->used)
            total += b->bytes;
    return total;
}

int TestKernelHeap(void)
{
    Size initial = HeapFreeBytes();
    if (initial != KERNEL_HEAP_SIZE - sizeof(Block) || kmalloc(0) || kmalloc(~0ULL) || !kfree(0))
        return 0;
    unsigned char *a = kmalloc(17);
    unsigned char *b = kmalloc(8193);
    unsigned char *c = kmalloc(1);
    if (!a || !b || !c || (((Size)a | (Size)b | (Size)c) & 15))
        return 0;
    a[16] = 19;
    c[0] = 31;
    for (Size i = 0; i < 8193; ++i)
        b[i] = (unsigned char)i;
    for (Size i = 0; i < 8193; ++i)
        if (b[i] != (unsigned char)i)
            return 0;
    if (a[16] != 19 || c[0] != 31 || kfree(b + 16) || !kfree(b) || kfree(b) || kmalloc(128) != b ||
        !kfree(a) || !kfree(b) || !kfree(c) || HeapFreeBytes() != initial)
        return 0;
    volatile unsigned char *whole = kmalloc(initial);
    if (!whole || kmalloc(1))
        return 0;
    for (Size i = 0; i < initial; i += PhysicalPageSize)
        whole[i] = (unsigned char)(i / PhysicalPageSize);
    whole[initial - 1] = 77;
    for (Size i = 0; i < initial; i += PhysicalPageSize)
        if (whole[i] != (unsigned char)(i / PhysicalPageSize))
            return 0;
    return whole[initial - 1] == 77 && kfree((void *)whole) && HeapFreeBytes() == initial;
}
