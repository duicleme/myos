#include "cursor.h"
// Save only the pixels covered by the arrow. Clip at the screen edges.
static const char shape[16][13] = {"#",         "##",         "#W#",         "#WW#",
                                   "#WWW#",     "#WWWW#",     "#WWWWW#",     "#WWWWWW#",
                                   "#WWWWWWW#", "#WWWWWWWW#", "#WWWW######", "#WW#WW#",
                                   "#W# #WW#",  "##  #WW#",   "     #WW#",   "      ##"};

static void Paint(Cursor *c, int restore)
{
    const Framebuffer *f = c->fb;
    int s = c->scale;
    for (int j = 0; j < 16 * s && (unsigned)(c->y + j) < f->height; j++) {
        volatile unsigned *p = f->pixels + (unsigned long long)(c->y + j) * f->stride + c->x;
        for (int i = 0; i < 12 * s && (unsigned)(c->x + i) < f->width; i++) {
            char v = shape[j / s][i / s];
            if (!v || v == ' ')
                continue;
            if (restore)
                p[i] = c->saved[j][i];
            else {
                c->saved[j][i] = p[i];
                p[i] = v == 'W' ? c->color : 0;
            }
        }
    }
}

void CursorHide(Cursor *c)
{
    if (c->visible) {
        Paint(c, 1);
        c->visible = 0;
    }
}

void CursorShow(Cursor *c, const Framebuffer *f, int x, int y, int scale, unsigned color)
{
    CursorHide(c);
    if (!f || !f->width || !f->height)
        return;
    c->fb = f;
    c->scale = scale < 1 ? 1 : scale > 3 ? 3 : scale;
    c->color = color;
    c->x = x < 0 ? 0 : (unsigned)x >= f->width ? (int)f->width - 1 : x;
    c->y = y < 0 ? 0 : (unsigned)y >= f->height ? (int)f->height - 1 : y;
    Paint(c, 0);
    c->visible = 1;
}

void CursorMove(Cursor *c, int x, int y)
{
    if (c->visible && (x != c->x || y != c->y))
        CursorShow(c, c->fb, x, y, c->scale, c->color);
}
