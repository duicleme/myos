#pragma once
#include "window.h"
typedef void (*GpuLog)(const char *);
void GpuInit(const Framebuffer *);
int GpuCommand(const char *, GpuLog);
int GpuFill(const Framebuffer *, int, int, int, int, unsigned);
int GpuPresent(const Framebuffer *, const Framebuffer *, Rect);
void GpuEndDesktop(void);
int GpuCube(const Framebuffer *, int height);
void GpuSurface(int add, unsigned long long bytes);
int GpuPointer(int x, int y, int scale);
void GpuWaitScan(Rect r);
void GpuUpdate(void);
int GpuAnimate(void);

int GpuBltFill(const Framebuffer *, int, int, int, int, unsigned);
int GpuBltCopy(const Framebuffer *, int, int, const Framebuffer *, int, int, int, int);
unsigned long long GpuBltLease(unsigned long long);
int GpuBltDrop(unsigned long long);
void GpuBltStop(void);
int GpuBltActive(void);
unsigned GpuBltGeneration(void);
int GpuTextCache(const Framebuffer *, int, int, int, int, int, int);

typedef struct {
    const Framebuffer *src;
    int x, y, sx, sy, w, h;
} BltLayer;

int GpuLayers(const Framebuffer *, const BltLayer *, int);

void GpuVideoSync(int active, unsigned long long ticksPerMs);
