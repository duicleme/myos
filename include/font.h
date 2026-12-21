#pragma once
#include "kernel.h"

// Native GOP colors. Zero opaque leaves the background unchanged.
typedef struct {
    unsigned scale, ink, paper;
    int opaque;
} FontStyle;

void FontChar(const Framebuffer *fb, int x, int y, unsigned char ch, FontStyle style);
void FontText(const Framebuffer *fb, int x, int y, const char *s, unsigned columns,
              FontStyle style);
void FontDemo(unsigned char (*scan)(void));
void FontScaleTest(const Framebuffer *f);
void TestFont2(unsigned char (*scan)(void));
