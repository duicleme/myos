#include "ui.h"
#include "graphics.h"
#include "font.h"

int ButtonPointer(ButtonState *st, const Button *list, int n, int x, int y, int down)
{
    int was = st->pressed;
    st->hot = 0;
    for (int i = 0; i < n; i++)
        if (list[i].enabled && Inside(list[i].box, x, y))
            st->hot = list[i].action;
    if (down && !was)
        st->pressed = st->hot ? st->hot : -1;
    if (down)
        st->focus = 0;
    if (!down)
        st->pressed = 0;
    return !down && was > 0 && was == st->hot ? was : 0;
}

int ButtonKey(ButtonState *st, const Button *list, int n, int key)
{
    int index = -1;
    for (int i = 0; i < n; i++)
        if (list[i].enabled && list[i].action == st->focus)
            index = i;
    if (key == 28 || key == 57)
        return index >= 0 ? st->focus : 0;
    if (key != 75 && key != 77)
        return 0;
    if (index < 0)
        index = key == 75 ? 0 : n - 1;
    for (int i = 0; i < n; i++) {
        index = (index + (key == 75 ? n - 1 : 1)) % n;
        if (list[index].enabled) {
            st->focus = list[index].action;
            break;
        }
    }
    return 0;
}

void ButtonPaint(const Framebuffer *f, int s, const Button *b, const ButtonState *st)
{
    Rect r = b->box;
    int hot = b->enabled && b->action == st->hot;
    int held = hot && st->pressed == b->action;
    int selected = b->enabled && b->selected;
    unsigned bg = !b->enabled ? 0x1b3045
                  : held      ? 0x3ab9aa
                  : hot       ? 0x89f8df
                  : selected  ? 0x65ead1
                              : 0x2b4561;
    unsigned fg = !b->enabled ? 0x7890a5 : (hot || selected) ? 0x092333 : 0xf0f6ff;
    GfxFill(f, r.x, r.y, r.w, r.h, GfxRGB(f, bg));
    if (b->enabled && st->focus == b->action)
        GfxRect(f, r.x - s, r.y - s, r.w + 2 * s, r.h + 2 * s, GfxRGB(f, 0xffbf79));
    int len = 0;
    while (b->label[len])
        len++;
    FontStyle font = {(unsigned)s, GfxRGB(f, fg), 0, 0};
    FontText(f, r.x + (r.w - len * 6 * s + s) / 2, r.y + (r.h - 7 * s) / 2 + (held ? s : 0),
             b->label, r.w / (6 * s), font);
}
