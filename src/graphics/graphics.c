#include "graphics.h"
#include "gpu.h"
#ifdef MYOS_SMP
#include <intrin.h>
#endif
static unsigned int PackChannel(unsigned int value, unsigned int mask)
{
    unsigned int result = 0;
    unsigned int maxValue = 0;

    for (unsigned int bits = mask; bits != 0; bits &= bits - 1)
        maxValue = (maxValue << 1) | 1;

    unsigned int scaled = (unsigned int)(((unsigned long long)value * maxValue + 127) / 255);
    for (; mask != 0; mask &= mask - 1, scaled >>= 1) {
        if (scaled & 1)
            result |= mask & (0u - mask);
    }
    return result;
}

unsigned int GfxRGB(const Framebuffer *fb, unsigned int rgb)
{
    return PackChannel((rgb >> 16) & 0xff, fb->redMask) |
           PackChannel((rgb >> 8) & 0xff, fb->greenMask) | PackChannel(rgb & 0xff, fb->blueMask);
}

typedef long long I64;

static void span(const Framebuffer *f, I64 x, I64 y, I64 end, unsigned c)
{
    if (y < 0 || y >= f->height)
        return;
    if (x < 0)
        x = 0;
    if (end > f->width)
        end = f->width;
    if (x >= end)
        return;
    volatile unsigned *p = f->pixels + y * f->stride + x;
#ifdef MYOS_SMP
    if (end - x >= 16) {
        __m128i v = _mm_set1_epi32((int)c);
        for (; end - x >= 16; x += 16, p += 16) {
            _mm_storeu_si128((__m128i *)p, v);
            _mm_storeu_si128((__m128i *)(p + 4), v);
            _mm_storeu_si128((__m128i *)(p + 8), v);
            _mm_storeu_si128((__m128i *)(p + 12), v);
        }
    }
#endif
    while (x++ < end)
        *p++ = c;
}

void GfxPixel(const Framebuffer *f, int x, int y, unsigned c)
{
    span(f, x, y, (I64)x + 1, c);
}

void GfxFill(const Framebuffer *f, int x, int y, int w, int h, unsigned c)
{
    I64 right = (I64)x + w, bottom = (I64)y + h;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (right > f->width) right = f->width;
    if (bottom > f->height) bottom = f->height;
    if (right <= x || bottom <= y) return;
    w = (int)(right - x);
    h = (int)(bottom - y);
#ifdef MYOS_SMP
    if (w >= 32 && h >= 4 && GpuFill(f, x, y, w, h, c))
        return;
#endif
    I64 end = (I64)y + h;
    if (end > f->height)
        end = f->height;
    for (I64 j = y < 0 ? 0 : y; j < end; j++)
        span(f, x, j, (I64)x + w, c);
}

void GfxRect(const Framebuffer *f, int x, int y, int w, int h, unsigned c)
{
    if (w <= 0 || h <= 0)
        return;
    I64 right = (I64)x + w, bottom = (I64)y + h;
    span(f, x, y, right, c);
    span(f, x, bottom - 1, right, c);
    for (I64 j = y < 0 ? 0 : y; j < bottom && j < f->height; j++) {
        span(f, x, j, (I64)x + 1, c);
        span(f, right - 1, j, right, c);
    }
}

// Rasterize along the major axis, skipping offscreen steps.
void GfxLine(const Framebuffer *f, int x, int y, int u, int v, unsigned c)
{
    I64 dx = (I64)u - x, dy = (I64)v - y;
    int sx = dx < 0 ? -1 : 1, sy = dy < 0 ? -1 : 1;
    dx *= sx;
    dy *= sy;
    if (!dx && !dy) {
        GfxPixel(f, x, y, c);
        return;
    }
    int steep = dy > dx, s = steep ? sy : sx;
    I64 a = steep ? y : x, n = steep ? dy : dx, m = steep ? dx : dy;
    I64 limit = steep ? f->height : f->width;
    I64 first = s > 0 ? -a : a - limit + 1, last = s > 0 ? limit - 1 - a : a;
    if (last > n)
        last = n;
    for (I64 i = first < 0 ? 0 : first; i <= last; i++) {
        I64 j = (I64)(((unsigned long long)i * m + n / 2) / n);
        I64 px = x + sx * (steep ? j : i), py = y + sy * (steep ? i : j);
        span(f, px, py, px + 1, c);
    }
}

static void pair(const Framebuffer *f, I64 x, I64 y, int d, unsigned c, int fill)
{
    if (fill)
        span(f, x - d, y, x + d + 1, c);
    else {
        span(f, x - d, y, x - d + 1, c);
        span(f, x + d, y, x + d + 1, c);
    }
}

void GfxCircle(const Framebuffer *f, int x, int y, int r, unsigned c, int fill)
{
    if (r < 0 || r > 65535)
        return;
    I64 a = x, b = y;
    for (int i = r, j = 0, e = 1 - r; i >= j; j++) {
        pair(f, a, b + j, i, c, fill);
        pair(f, a, b - j, i, c, fill);
        pair(f, a, b + i, j, c, fill);
        pair(f, a, b - i, j, c, fill);
        if (e < 0)
            e += 2 * j + 3;
        else {
            e += 2 * (j - i) + 5;
            i--;
        }
    }
}
