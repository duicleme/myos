#pragma once
#include "kernel.h"
// Signed pixel coordinates. Colors are native values from GfxRGB.
unsigned GfxRGB(const Framebuffer *fb, unsigned rgb);
void GfxPixel(const Framebuffer *fb, int x, int y, unsigned color);
void GfxFill(const Framebuffer *fb, int x, int y, int w, int h, unsigned color);
void GfxRect(const Framebuffer *fb, int x, int y, int w, int h, unsigned color);
void GfxLine(const Framebuffer *fb, int x, int y, int x2, int y2, unsigned color);
void GfxCircle(const Framebuffer *fb, int x, int y, int radius, unsigned color, int filled);
void GfxDemo(unsigned char (*scan)(void));
