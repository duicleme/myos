#include "compositor.h"
#include "gpu.h"
#include "graphics.h"
#include "font.h"
#ifdef MYOS_SMP
#include <intrin.h>
#endif
static int lo(int a, int b)
{
    return a < b ? a : b;
}

static int hi(int a, int b)
{
    return a > b ? a : b;
}

void Invalidate(Wm *m, Rect r)
{
    Rect *d = &m->dirty;
    if (!d->w) {
        *d = r;
        return;
    }
    int right = hi(d->x + d->w, r.x + r.w), bottom = hi(d->y + d->h, r.y + r.h);
    d->x = lo(d->x, r.x);
    d->y = lo(d->y, r.y);
    d->w = right - d->x;
    d->h = bottom - d->y;
}

#define CopyRect(a, b, c, d) CopyRows(a, b, c, d, 1)

static void CopyRows(const Framebuffer *to, const Framebuffer *from, Rect box, Rect clip, int allow)
{
    int a = hi(box.x, clip.x), b = hi(box.y, clip.y);
    int end = lo(box.x + box.w, clip.x + clip.w), bottom = lo(box.y + box.h, clip.y + clip.h);
    (void)allow;
    if (a >= end || b >= bottom)
        return;
#ifdef MYOS_SMP
    if (allow && to->pixels != from->pixels &&
        GpuBltCopy(to, a, b, from, a - box.x, b - box.y, end - a, bottom - b))
        return;
#endif
    for (int y = b; y < bottom; y++) {
        volatile unsigned *dst = to->pixels + (unsigned long long)y * to->stride + a;
        const volatile unsigned *src =
            from->pixels + (unsigned long long)(y - box.y) * from->stride + (a - box.x);
        int i = 0;
#ifdef MYOS_SMP
        for (; i + 4 <= end - a; i += 4) {
            __m128i p = _mm_loadu_si128((const __m128i *)(src + i));
            _mm_storeu_si128((__m128i *)(dst + i), p);
        }
#endif
        for (; i < end - a; i++)
            dst[i] = src[i];
    }
}
#ifdef MYOS_SMP
#include "smp.h"
#include <intrin.h>

/* Workers copy disjoint rows. Join before restoring the software cursor. */
static struct {
    const Framebuffer *to, *from;
    Rect full, clip;
    volatile long row;
} batch;

static void rowsJob(unsigned cpu)
{
    (void)cpu;
    for (;;) {
        int y = _InterlockedExchangeAdd(&batch.row, 32);
        if (y >= batch.clip.h)
            break;
        Rect r = batch.clip;
        r.y += y;
        r.h = lo(32, r.h - y);
        CopyRows(batch.to, batch.from, batch.full, r, 0);
    }
    _mm_sfence();
}

static void displayCopy(Wm *m, Rect full, Rect d)
{
    GpuWaitScan(d);
    if (GpuBltCopy(m->screen, d.x, d.y, &m->back, d.x, d.y, d.w, d.h))
        return;
    if (d.w < 320 || d.h < 192 || SmpCount() < 2) {
        CopyRect(m->screen, &m->back, full, d);
        return;
    }
    batch.to = m->screen;
    batch.from = &m->back;
    batch.full = full;
    batch.clip = d;
    batch.row = 0;
    unsigned slots[3], n = 0;
    for (; n < 3 && n + 1 < SmpCount(); n++) {
        slots[n] = SmpSubmit(rowsJob);
        if (!slots[n])
            break;
    }
    rowsJob(0);
    while (n) {
        --n;
        while (!SmpDone(slots[n]))
            _mm_pause();
    }
}
#else
#define displayCopy(m, f, d) CopyRect((m)->screen, &(m)->back, f, d)
#endif
static void Compose(Wm *m)
{
    Rect d = m->dirty;
    if (!d.w)
        return;
    Framebuffer *f = &m->back;
    int s = m->scale;
    unsigned bg = GfxRGB(f, 0x091523), mint = GfxRGB(f, 0x65ead1);
    FontStyle st = {(unsigned)s, mint, 0, 0};
    /* Keep painter order. A fully covering opaque layer supersedes
       every lower window in this dirty region. */
    BltLayer layers[WM_LIMIT];
    int count = 0, covered = 0;
    for (int i = 0; i < m->count; i++) {
        Window *win = m->order[i];
        if (win->mini)
            continue;
        Rect box = win->box;
        int x = hi(box.x, d.x), y = hi(box.y, d.y);
        int w = lo(box.x + box.w, d.x + d.w) - x, h = lo(box.y + box.h, d.y + d.h) - y;
        if (w <= 0 || h <= 0)
            continue;
        if (w == d.w && h == d.h) {
            count = 0;
            covered = 1;
        }
        layers[count++] = (BltLayer){&win->surface, x, y, x - box.x, y - box.y, w, h};
    }
    if (!covered)
        GfxFill(f, d.x, d.y, d.w, d.h, bg);
    if (!m->overlay && d.y < 17 * s) {
        FontText(f, 6 * s, 5 * s, "MyOS / 26", 12, st);
        st.ink = GfxRGB(f, 0xa2b8cd);
        FontText(f, m->width - 137 * s, 5 * s, "TAB Focus   ESC Shell", 22, st);
    }
    if (d.y + d.h > m->desk) {
        GfxFill(f, 0, m->desk, m->width, m->height - m->desk, GfxRGB(f, 0x102237));
        int step = m->width / WM_LIMIT;
        for (int i = 0; i < WM_LIMIT; i++) {
            Window *w = m->windows + i;
            if (!w->live)
                continue;
            int x = i * step;
            st.ink = w->active ? mint : GfxRGB(f, w->mini ? 0x8da1b8 : 0xd4e1ef);
            GfxFill(f, x + 2 * s, m->desk + 2 * s, step - 4 * s, s, st.ink);
            FontText(f, x + 3 * s, m->desk + 7 * s, w->title, (unsigned)((step - 4 * s) / (6 * s)),
                     st);
        }
    }
#ifdef MYOS_SMP
    if (!GpuLayers(f, layers, count))
#endif
        for (int i = 0; i < count; i++) {
            BltLayer *l = layers + i;
            Rect box = {l->x - l->sx, l->y - l->sy, l->sx + l->w, l->sy + l->h};
            Rect clip = {l->x, l->y, l->w, l->h};
            CopyRect(f, l->src, box, clip);
        }
    if (m->overlay)
        m->overlay(f);

    m->dirty.w = 0;
}

void Present(Wm *m)
{
    Rect d = m->dirty, full = {0, 0, m->width, m->height};
    if (!d.w)
        return;
    Compose(m);
#ifdef MYOS_SMP
    if (GpuPresent(m->screen, &m->back, d))
        return;
#endif
    displayCopy(m, full, d);
#ifdef MYOS_SMP
    GpuUpdate();
#endif
}

// The physical display always receives final pixels, including the arrow.
// Restore the saved background only in RAM, never on the live display.
void PresentPointer(Wm *m, Cursor *c)
{
    int scale = m->width >= 2160 ? 3 : m->width >= 1024 ? 2 : 1;
    int moved = !c->fb || c->x != m->x || c->y != m->y;
    Rect d = m->dirty, full = {0, 0, m->width, m->height};
    if (!moved && !d.w)
        return;
    Rect old = {c->x, c->y, 12 * c->scale, 16 * c->scale};
    Rect now = {m->x, m->y, 12 * scale, 16 * scale};
    if (d.w)
        Compose(m);
#ifdef MYOS_SMP
    if (GpuPointer(m->x, m->y, scale)) {
        int first = !c->fb;
        c->fb = &m->back;
        c->x = m->x;
        c->y = m->y;
        c->scale = scale;
        if (first)
            d = full;
        if (!d.w || GpuPresent(m->screen, &m->back, d))
            return;
        d = full;
    }
#endif
    CursorShow(c, &m->back, m->x, m->y, scale, GfxRGB(&m->back, 0xffffff));
#ifdef MYOS_SMP
    Rect flip = d;
    if (moved) {
        Invalidate(m, now);
        if (old.w)
            Invalidate(m, old);
        if (d.w)
            Invalidate(m, d);
        flip = m->dirty;
        m->dirty.w = 0;
    }
    if (GpuPresent(m->screen, &m->back, flip)) {
        CursorHide(c);
        return;
    }
#endif
    if (moved)
        CopyRect(m->screen, &m->back, full, now);
    if (d.w)
        displayCopy(m, full, d);
    if (moved && old.w)
        CopyRect(m->screen, &m->back, full, old);
    CursorHide(c);
#ifdef MYOS_SMP
    GpuUpdate();
#endif
}
