#pragma once
#include "wm.h"
#include "graphics.h"

/* All geometry is in client pixels. Position is measured in content units. */
typedef struct {
    int x, y, w, h, limit, page, thumb, travel, offset;
} VBar;

typedef struct {
    int held, grip;
} VDrag;

static int vClamp(int v, int limit)
{
    return v < 0 ? 0 : v > limit ? limit : v;
}

static VBar vMake(int right, int y, int bottom, int s, int total, int page, int top)
{
    VBar b = {0};
    if (total <= page || page < 1 || bottom - y < 4 * s)
        return b;
    b.w = 10 * s;
    b.x = right - b.w;
    b.y = y;
    b.h = bottom - y;
    b.limit = total - page;
    b.page = page;
    b.thumb = (int)((long long)b.h * page / total);
    if (b.thumb < 12 * s)
        b.thumb = 12 * s;
    if (b.thumb > b.h - 2 * s)
        b.thumb = b.h - 2 * s;
    b.travel = b.h - b.thumb;
    b.offset = (int)(((long long)vClamp(top, b.limit) * b.travel + b.limit / 2) / b.limit);
    return b;
}

static void vDraw(const Framebuffer *f, VBar b, const VDrag *d)
{
    if (!b.limit)
        return;
    int s = b.w / 10;
    GfxFill(f, b.x, b.y, b.w, b.h, GfxRGB(f, 0x172e44));
    GfxFill(f, b.x + 2 * s, b.y + b.offset, 6 * s, b.thumb,
            GfxRGB(f, d->held ? 0x65ead1 : 0x749db4));
    if (b.thumb >= 16 * s)
        for (int j = -1; j <= 1; j++)
            GfxFill(f, b.x + 3 * s, b.y + b.offset + b.thumb / 2 + j * 3 * s, 4 * s, s,
                    GfxRGB(f, 0x223e57));
}

static int vInput(VBar b, VDrag *d, WmEvent e, int *top)
{
    if (!b.limit || e.type == WM_BLUR || e.type == WM_MIN || e.type == WM_RESIZE ||
        e.type == WM_RESTORE || e.type == WM_MAX) {
        d->held = 0;
        return 0;
    }
    int y = e.y - b.y;
    if (e.type == WM_DOWN && (e.detail & 1) && e.x >= b.x && e.x < b.x + b.w && y >= 0 && y < b.h) {
        if (y < b.offset || y >= b.offset + b.thumb) {
            *top = vClamp(*top + (y < b.offset ? -b.page : b.page), b.limit);
            d->held = 2;
        } else {
            d->held = 1;
            d->grip = y - b.offset;
        }
        return 1;
    }
    if (d->held && (e.type == WM_MOTION || e.type == WM_UP)) {
        if (d->held == 1) {
            int pos = vClamp(y - d->grip, b.travel);
            *top = (int)(((long long)pos * b.limit + b.travel / 2) / b.travel);
        }
        if (e.type == WM_UP)
            d->held = 0;
        return 1;
    }
    return 0;
}
