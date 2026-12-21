#ifndef KERNEL_H
#define KERNEL_H

typedef struct {
    volatile unsigned int *pixels;
    unsigned long long size;
    unsigned int width, height, stride;
    unsigned int redMask, greenMask, blueMask;
} Framebuffer;

typedef struct {
    const unsigned char *entries;
    unsigned long long size, descriptorSize;
    unsigned int descriptorVersion;
} BootMemoryMap;

__declspec(noreturn) void KernelMain(const Framebuffer *fb, const BootMemoryMap *map);
__declspec(noreturn) void KernelBootError(const Framebuffer *fb);

#endif
