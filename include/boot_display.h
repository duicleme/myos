#pragma once
#include "kernel.h"

// The firmware framebuffer remains valid for the lifetime of the kernel.
const Framebuffer *BootFramebuffer(void);
void FillRect(const Framebuffer *fb, unsigned x, unsigned y, unsigned width, unsigned height,
              unsigned color);
void DrawText(const Framebuffer *fb, const char *message, unsigned x, unsigned y, unsigned scale,
              unsigned color, unsigned maxColumns);
unsigned UiScale(const Framebuffer *fb, unsigned base);
void CanvasStart(void);
void CanvasShow(const unsigned *src, unsigned night);
const char *BootDisplaySize(void);
