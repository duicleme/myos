#pragma once
typedef unsigned long long VmmAddress;
#define VMM_BASE 0xffff800000000000ULL
#define VMM_SIZE 0x200000ULL

int InitializeVirtualMemory(void);
int MapPage(VmmAddress va, VmmAddress pa);
VmmAddress TranslateAddress(VmmAddress va);
VmmAddress UnmapPage(VmmAddress va);
int TestVirtualMemory(void);
int MapMmioPage(VmmAddress va, VmmAddress pa);

VmmAddress MapScanout(VmmAddress pa, unsigned pages);
void UnmapScanout(void);
