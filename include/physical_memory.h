#ifndef PHYSICAL_MEMORY_H
#define PHYSICAL_MEMORY_H

#include "kernel.h"

enum { PhysicalPageSize = 4096 };

int InitializePhysicalMemory(const BootMemoryMap *map, const Framebuffer *fb);
unsigned long long AllocatePhysicalPage(void);
int FreePhysicalPage(unsigned long long address);
unsigned long long FreePhysicalPageCount(void);

unsigned long long AllocatePageRun(unsigned count);

int FirmwareConflict(unsigned long long start, unsigned long long bytes);
#endif
