#pragma once
#include "window.h"

// Widget coordinates are relative to the parent framebuffer.
typedef struct {
    Rect box;
    const char *label;
    int action, enabled, selected;
} Button;

typedef struct {
    int hot, pressed, focus;
} ButtonState;

int ButtonPointer(ButtonState *state, const Button *list, int count, int x, int y, int down);
int ButtonKey(ButtonState *state, const Button *list, int count, int scan);
void ButtonPaint(const Framebuffer *f, int s, const Button *button, const ButtonState *state);

#define MENU_ROWS 8

typedef struct {
    const char *label;
    int action, enabled, checked;
} MenuItem;

typedef struct {
    Rect box;
    int scale, count, hot, pressed;
    MenuItem items[MENU_ROWS];
} Menu;

void MenuOpen(Menu *p, int x, int y, int width, int height, int scale, int count);
void MenuStep(Menu *p, int direction);
int MenuPointer(Menu *p, int x, int y, int down);
int MenuSelect(const Menu *p);
void MenuPaint(const Framebuffer *f, const Menu *p);
