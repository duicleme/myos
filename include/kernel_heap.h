#pragma once
#define KERNEL_HEAP_SIZE (256ULL * 1024)
int InitializeKernelHeap(void);
void *kmalloc(unsigned long long bytes);
int kfree(void *ptr);
unsigned long long HeapFreeBytes(void);
int TestKernelHeap(void);
