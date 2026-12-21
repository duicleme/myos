#pragma once
#include "kernel.h"

typedef struct {
    int x, y, w, h;
} Rect;
typedef struct Window Window;
typedef void (*Painter)(Window *, const Framebuffer *);

struct Window {
    int id, live, mini, maxi, active, scale;
    Rect box, restore;
    char title[64];
    Framebuffer surface;
    Painter paint;
    void *data;
};

int SurfaceNew(Framebuffer *dst, const Framebuffer *screen);
void SurfaceDrop(Framebuffer *f);
void WindowDraw(Window *w);
Rect WindowPaintClient(Window *w);
void WindowMove(Window *w, Rect r);
void WindowMax(Window *w, int width, int height);
int Inside(Rect r, int x, int y);
