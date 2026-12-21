#pragma once
#include "window.h"
#define WM_LIMIT 8
#define WM_QUEUE 128

enum {
    WM_OPEN,
    WM_FOCUS,
    WM_BLUR,
    WM_MOVE,
    WM_RESIZE,
    WM_MIN,
    WM_MAX,
    WM_RESTORE,
    WM_CLOSE,
    WM_REQUEST,
    WM_DOWN,
    WM_UP,
    WM_MOTION,
    WM_KEY
};

typedef struct {
    int type, id, x, y, detail;
} WmEvent;

typedef struct {
    const Framebuffer *screen;
    Framebuffer back;
    Window windows[WM_LIMIT];
    Window *order[WM_LIMIT], *focus, *grab, *guard;
    int count, next, scale, width, height, desk, ceiling;
    void (*overlay)(const Framebuffer *);
    int x, y, buttons, drag, sx, sy;
    Rect original, dirty;
    WmEvent queue[WM_QUEUE];
    unsigned head, tail, dropped;
} Wm;

int WmInit(Wm *m, const Framebuffer *screen);
Window *WmCreate(Wm *m, const char *title, Rect r, Painter paint, void *data);
void WmClose(Wm *m, Window *w);
void WmFocus(Wm *m, Window *w);
void WmRedraw(Wm *m, Window *w);
void WmPointer(Wm *m, int x, int y, int buttons);
void WmKey(Wm *m, int scan);
int WmPoll(Wm *m, WmEvent *out);
void WmShutdown(Wm *m);
int WmTest(void);

void WmMinimize(Wm *m, Window *w);
void WmToggleMax(Wm *m, Window *w);
