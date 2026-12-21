#pragma once
#include "kernel.h"

typedef struct {
    const Framebuffer *fb;
    int x, y, scale, visible;
    unsigned color;
    unsigned saved[48][36];
} Cursor;

// Zero initialize once. Hide before changing the underlying scene.
void CursorHide(Cursor *c);
void CursorShow(Cursor *c, const Framebuffer *fb, int x, int y, int scale, unsigned color);
void CursorMove(Cursor *c, int x, int y);
int MouseTest(void);
