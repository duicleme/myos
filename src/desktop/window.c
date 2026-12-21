#include "window.h"
#include "gpu.h"
#include "graphics.h"
#include "font.h"
#include "physical_memory.h"

int SurfaceNew(Framebuffer *dst, const Framebuffer *screen)
{
    unsigned long long bytes = 4ULL * screen->width * screen->height;
    unsigned long long p = 0;
#ifdef MYOS_SMP
    p = GpuBltLease(bytes);
#endif
    if (!p)
        p = AllocatePageRun((unsigned)((bytes + 4095) / 4096));
    if (!p)
        return 0;
    *dst = *screen;
    dst->stride = screen->width;
    dst->size = bytes;
#ifdef MYOS_SMP
    GpuSurface(1, bytes);
#endif
    dst->pixels = (volatile unsigned *)p;
    return 1;
}

void SurfaceDrop(Framebuffer *f)
{
    if (!f->pixels)
        return;
#ifdef MYOS_SMP
    GpuSurface(0, f->size);
    if (GpuBltDrop((unsigned long long)f->pixels)) {
        f->pixels = 0;
        return;
    }
#endif
    for (unsigned long long i = 0; i < f->size; i += 4096)
        FreePhysicalPage((unsigned long long)f->pixels + i);
    f->pixels = 0;
}

int Inside(Rect r, int x, int y)
{
    return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

void WindowMove(Window *w, Rect r)
{
    w->box = r;
}

void WindowMax(Window *w, int width, int height)
{
    if (w->maxi)
        w->box = w->restore;
    else {
        Rect full = {0, 0, width, height};
        w->restore = w->box;
        w->box = full;
    }
    w->maxi = !w->maxi;
}

// Draw chrome in the window's private buffer. Client coordinates start at (0,0).
void WindowDraw(Window *w)
{
    int s = w->scale, b = w->box.w, h = w->box.h, t = 18 * s;
    Framebuffer f = w->surface;
    f.width = b;
    f.height = h;
    unsigned ink = GfxRGB(&f, w->active ? 0x092333 : 0xd4e1ef);
    unsigned bar = GfxRGB(&f, w->active ? 0x65ead1 : 0x2c435f);
    GfxFill(&f, 0, 0, b, t, bar);
    GfxFill(&f, 0, t, b, h - t, GfxRGB(&f, 0x15283e));
    GfxRect(&f, 0, 0, b, h, bar);
    FontStyle style = {(unsigned)s, ink, 0, 0};
    FontText(&f, 5 * s, 5 * s, w->title, (unsigned)((b - 58 * s) / (6 * s)), style);
    int x = b - 9 * s, y = 9 * s;
    GfxLine(&f, x - 3 * s, y - 3 * s, x + 3 * s, y + 3 * s, ink);
    GfxLine(&f, x + 3 * s, y - 3 * s, x - 3 * s, y + 3 * s, ink);
    x -= 17 * s;
    GfxRect(&f, x - 3 * s, y - 3 * s, 6 * s, 6 * s, ink);
    if (w->maxi)
        GfxRect(&f, x - s, y - 5 * s, 6 * s, 6 * s, ink);
    GfxFill(&f, x - 20 * s, y + 2 * s, 6 * s, s, ink);
    if (!w->maxi)
        for (int i = 4; i <= 8; i += 4)
            GfxLine(&f, b - i * s, h - 2 * s, b - 2 * s, h - i * s, bar);
    WindowPaintClient(w);
}

/* Repaint an opaque client that owns every pixel in its content area.
 * Avoid clearing the full window and rebuilding decorations on video ticks. */
Rect WindowPaintClient(Window *w)
{
    int s = w->scale;
    Rect area = {w->box.x + 2 * s, w->box.y + 18 * s, w->box.w - 4 * s, w->box.h - 21 * s};
    Framebuffer f = w->surface;
    f.pixels += (unsigned long long)18 * s * f.stride + 2 * s;
    f.width = area.w;
    f.height = area.h;
    f.size = 4ULL * ((f.height - 1) * f.stride + f.width);
    if (w->paint)
        w->paint(w, &f);
    return area;
}
