#include "compositor.h"

static int clamp(int x, int a, int b)
{
    return x < a ? a : x > b ? b : x;
}

static void emit(Wm *m, Window *w, int type, int detail)
{
    if (!w)
        return;
    WmEvent e = {type, w->id, m->x - w->box.x - 2 * m->scale, m->y - w->box.y - 18 * m->scale,
                 detail};
    if (type == WM_MOVE) {
        e.x = w->box.x;
        e.y = w->box.y;
    }
    if (type == WM_RESIZE) {
        e.x = w->box.w;
        e.y = w->box.h;
    }
    unsigned prev = (m->head + WM_QUEUE - 1) % WM_QUEUE;
    if (m->head != m->tail && m->queue[prev].id == e.id && m->queue[prev].type == type &&
        (type == WM_MOTION || type == WM_MOVE || type == WM_RESIZE)) {
        m->queue[prev] = e;
        return;
    }
    unsigned n = (m->head + 1) % WM_QUEUE;
    if (n == m->tail) {
        m->tail = (m->tail + 1) % WM_QUEUE;
        m->dropped++;
    }
    m->queue[m->head] = e;
    m->head = n;
}

int WmPoll(Wm *m, WmEvent *out)
{
    if (m->head == m->tail)
        return 0;
    *out = m->queue[m->tail];
    m->tail = (m->tail + 1) % WM_QUEUE;
    return 1;
}

static void dock(Wm *m)
{
    Rect r = {0, m->desk, m->width, m->height - m->desk};
    Invalidate(m, r);
}

int WmInit(Wm *m, const Framebuffer *f)
{
    if (!f || f->width < 640 || f->height < 400 || f->width > 8192 || f->height > 8192)
        return 0;
    for (unsigned i = 0; i < sizeof(*m); i++)
        ((unsigned char *)m)[i] = 0;
    m->screen = f;
    m->width = f->width;
    m->height = f->height;
    m->scale = f->width >= 1800 && f->height >= 960   ? 3
               : f->width >= 1120 && f->height >= 660 ? 2
                                                      : 1;
    m->desk = m->height - 19 * m->scale;
    m->x = m->width / 2;
    m->y = m->height / 2;
    m->dirty.w = m->width;
    m->dirty.h = m->height;
    return SurfaceNew(&m->back, f);
}

void WmRedraw(Wm *m, Window *w)
{
    if (!w || !w->live || w->mini)
        return;
    WindowDraw(w);
    Invalidate(m, w->box);
}

void WmFocus(Wm *m, Window *w)
{
    if (w && !w->live)
        return;
    if (m->focus == w)
        return;
    if (m->focus) {
        m->focus->active = 0;
        emit(m, m->focus, WM_BLUR, 0);
        WmRedraw(m, m->focus);
    }
    m->focus = w;
    dock(m);
    if (!w)
        return;
    if (w->mini) {
        w->mini = 0;
        emit(m, w, WM_RESTORE, 0);
    }
    int i = 0;
    while (i < m->count && m->order[i] != w)
        i++;
    for (; i < m->count - 1; i++)
        m->order[i] = m->order[i + 1];
    m->order[m->count - 1] = w;
    w->active = 1;
    WmRedraw(m, w);
    emit(m, w, WM_FOCUS, 0);
}

static Window *top(Wm *m)
{
    for (int i = m->count - 1; i >= 0; i--)
        if (!m->order[i]->mini)
            return m->order[i];
    return 0;
}

Window *WmCreate(Wm *m, const char *title, Rect r, Painter paint, void *data)
{
    if (m->count >= WM_LIMIT)
        return 0;
    Window *w = m->windows;
    while (w->live)
        w++;
    if (!SurfaceNew(&w->surface, m->screen))
        return 0;
    int s = m->scale;
    r.w = clamp(r.w, 135 * s, m->width);
    r.h = clamp(r.h, 76 * s, m->desk - m->ceiling);
    r.x = clamp(r.x, 0, m->width - r.w);
    r.y = clamp(r.y, m->ceiling, m->desk - r.h);
    w->box = r;
    w->id = ++m->next;
    w->scale = s;
    w->live = 1;
    w->mini = w->maxi = w->active = 0;
    w->paint = paint;
    w->data = data;
    int i = 0;
    for (; i < 63 && title[i]; i++)
        w->title[i] = title[i];
    w->title[i] = 0;
    m->order[m->count++] = w;
    emit(m, w, WM_OPEN, 0);
    WmFocus(m, w);
    return w;
}

void WmClose(Wm *m, Window *w)
{
    if (!w || !w->live)
        return;
    if (m->grab == w) {
        m->grab = 0;
        m->drag = 0;
    }
    if (m->focus == w)
        WmFocus(m, 0);
    Invalidate(m, w->box);
    dock(m);
    emit(m, w, WM_CLOSE, 0);
    int i = 0;
    while (i < m->count && m->order[i] != w)
        i++;
    for (; i < m->count - 1; i++)
        m->order[i] = m->order[i + 1];
    m->count--;
    w->live = 0;
    SurfaceDrop(&w->surface);
    WmFocus(m, top(m));
}

void WmShutdown(Wm *m)
{
    while (m->count)
        WmClose(m, m->order[m->count - 1]);
    SurfaceDrop(&m->back);
}

void WmKey(Wm *m, int scan)
{
    if (scan == 15 && !m->grab) {
        for (int i = 0; i < m->count; i++)
            if (!m->order[i]->mini) {
                WmFocus(m, m->order[i]);
                return;
            }
    }
    emit(m, m->focus, WM_KEY, scan);
}

// Bit mask for drag edges. 16 moves the frame, 0 captures client input.
enum { LEFT = 1, RIGHT = 2, TOP = 4, BOTTOM = 8, MOVE = 16 };

static void drag(Wm *m)
{
    Window *w = m->grab;
    Rect r = m->original;
    int dx = m->x - m->sx, dy = m->y - m->sy, k = m->drag;
    int right = r.x + r.w, bottom = r.y + r.h, minw = 135 * m->scale, minh = 76 * m->scale;
    if (k == MOVE) {
        r.x = clamp(r.x + dx, 0, m->width - r.w);
        r.y = clamp(r.y + dy, m->ceiling, m->desk - r.h);
    } else {
        if (k & LEFT) {
            r.x = clamp(r.x + dx, 0, right - minw);
            r.w = right - r.x;
        }
        if (k & TOP) {
            r.y = clamp(r.y + dy, m->ceiling, bottom - minh);
            r.h = bottom - r.y;
        }
        if (k & RIGHT)
            r.w = clamp(r.w + dx, minw, m->width - r.x);
        if (k & BOTTOM)
            r.h = clamp(r.h + dy, minh, m->desk - r.y);
    }
    if (r.x == w->box.x && r.y == w->box.y && r.w == w->box.w && r.h == w->box.h)
        return;
    Invalidate(m, w->box);
    WindowMove(w, r);
    Invalidate(m, r);
    if (k != MOVE)
        WindowDraw(w);
    emit(m, w, k == MOVE ? WM_MOVE : WM_RESIZE, 0);
}

void WmPointer(Wm *m, int x, int y, int buttons)
{
    int old = m->buttons, s = m->scale;
    int press = buttons & ~old, release = old & ~buttons;
    m->x = x = clamp(x, 0, m->width - 1);
    m->y = y = clamp(y, 0, m->height - 1);
    m->buttons = buttons;
    if (m->grab) {
        if (m->drag)
            drag(m);
        else {
            if (press)
                emit(m, m->grab, WM_DOWN, press);
            if (release)
                emit(m, m->grab, WM_UP, release);
            if (!press && !release)
                emit(m, m->grab, WM_MOTION, buttons);
        }
        if (m->drag ? !(buttons & 1) : !buttons) {
            m->grab = 0;
            m->drag = 0;
        }
        return;
    }
    if (y >= m->desk) {
        int slot = x / (m->width / WM_LIMIT);
        if ((press & 1) && slot < WM_LIMIT && m->windows[slot].live)
            WmFocus(m, m->windows + slot);
        return;
    }
    Window *w = 0;
    for (int i = m->count - 1; i >= 0; i--) {
        Window *p = m->order[i];
        if (!p->mini && Inside(p->box, x, y)) {
            w = p;
            break;
        }
    }
    if (!w)
        return;
    Rect r = w->box;
    int a = x - r.x, b = y - r.y, d = r.w - a;
    if (!press) {
        if (!buttons && !release && b >= 18 * s)
            emit(m, w, WM_MOTION, 0);
        return;
    }
    WmFocus(m, w);
    if ((press & 1) && b < 18 * s && d <= 51 * s) {
        if (d <= 17 * s) {
            if (w == m->guard)
                emit(m, w, WM_REQUEST, 0);
            else
                WmClose(m, w);
            return;
        }
        if (d <= 34 * s)
            WmToggleMax(m, w);
        else
            WmMinimize(m, w);
        return;
    }
    int k = 0;
    if ((press & 1) && !w->maxi) {
        int edge = (d <= 9 * s && r.h - b <= 9 * s) ? 9 * s : 3 * s;
        if (a < edge)
            k |= LEFT;
        if (d <= edge)
            k |= RIGHT;
        if (b < edge)
            k |= TOP;
        if (r.h - b <= edge)
            k |= BOTTOM;
        if (!k && b < 18 * s)
            k = MOVE;
    }
    if (!k && b < 18 * s)
        return;
    m->grab = w;
    m->drag = k;
    m->sx = x;
    m->sy = y;
    m->original = r;
    if (!k)
        emit(m, w, WM_DOWN, press);
}

void WmMinimize(Wm *m, Window *w)
{
    if (!w || !w->live || w->mini)
        return;
    Invalidate(m, w->box);
    w->mini = 1;
    emit(m, w, WM_MIN, 0);
    WmFocus(m, top(m));
    dock(m);
}

void WmToggleMax(Wm *m, Window *w)
{
    if (!w || !w->live)
        return;
    WmFocus(m, w);
    Invalidate(m, w->box);
    WindowMax(w, m->width, m->desk - m->ceiling);
    if (w->maxi)
        w->box.y = m->ceiling;
    WmRedraw(m, w);
    emit(m, w, w->maxi ? WM_MAX : WM_RESTORE, 0);
}
