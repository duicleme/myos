#include "ui.h"
#include "graphics.h"
#include "font.h"

void MenuOpen(Menu *p, int x, int y, int w, int h, int s, int n)
{
    if (n < 0)
        n = 0;
    if (n > MENU_ROWS)
        n = MENU_ROWS;
    p->scale = s;
    p->count = n;
    p->pressed = -1;
    p->hot = -1;
    Rect r = {x, y, 139 * s, (n * 18 + 6) * s};
    if (x + r.w > w)
        r.x = w - r.w;
    if (y + r.h > h)
        r.y = h - r.h;
    if (r.x < 0)
        r.x = 0;
    if (r.y < 0)
        r.y = 0;
    p->box = r;
}

void MenuStep(Menu *p, int dir)
{
    int k = p->hot;
    if (k < 0)
        k = dir > 0 ? p->count - 1 : 0;
    for (int i = 0; i < p->count; i++) {
        k = (k + p->count + dir) % p->count;
        if (p->items[k].enabled) {
            p->hot = k;
            return;
        }
    }
}

int MenuSelect(const Menu *p)
{
    int k = p->hot;
    return k >= 0 && k < p->count && p->items[k].enabled ? p->items[k].action : 0;
}

int MenuPointer(Menu *p, int x, int y, int down)
{
    int s = p->scale, prev = p->pressed;
    int dy = y - p->box.y - 3 * s;
    p->hot = -1;
    if (Inside(p->box, x, y) && dy >= 0 && dy < 18 * s * p->count) {
        int i = dy / (18 * s);
        if (p->items[i].enabled)
            p->hot = i;
    }
    if (down && prev == -1)
        p->pressed = p->hot < 0 ? -2 : p->hot;
    if (!down)
        p->pressed = -1;
    return !down && prev == p->hot ? MenuSelect(p) : 0;
}

void MenuPaint(const Framebuffer *f, const Menu *p)
{
    Rect r = p->box;
    int s = p->scale;
    GfxFill(f, r.x, r.y, r.w, r.h, GfxRGB(f, 0x1c334c));
    GfxRect(f, r.x, r.y, r.w, r.h, GfxRGB(f, 0x58728c));
    for (int i = 0; i < p->count; i++) {
        const MenuItem *it = p->items + i;
        int y = r.y + (3 + i * 18) * s;
        int hot = p->hot == i;
        if (hot)
            GfxFill(f, r.x + 3 * s, y, r.w - 6 * s, 18 * s,
                    GfxRGB(f, p->pressed == i ? 0x3ab9aa : 0x65ead1));
        FontStyle style = {(unsigned)s,
                           GfxRGB(f, !it->enabled ? 0x8394a6
                                     : hot        ? 0x092333
                                                  : 0xe6f2ff),
                           0, 0};
        FontText(f, r.x + 16 * s, y + 5 * s, it->label, 19, style);
        if (it->checked) {
            unsigned ink = hot ? style.ink : GfxRGB(f, 0x65ead1);
            GfxLine(f, r.x + 6 * s, y + 9 * s, r.x + 8 * s, y + 11 * s, ink);
            GfxLine(f, r.x + 8 * s, y + 11 * s, r.x + 13 * s, y + 5 * s, ink);
        }
    }
}
