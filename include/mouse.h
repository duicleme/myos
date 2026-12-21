#pragma once
#include "kernel.h"

typedef struct {
    int dx, dy, left, right;
} MouseEvent;

int InitializeMouse(void);
MouseEvent ReadMouse(void);
void StopMouse(void);
void ShowCursor(const Framebuffer *fb, int x, int y, unsigned int white);
void HideCursor(const Framebuffer *fb);

int PointerStart(void);
void PointerStop(void);
int PointerRead(MouseEvent *e);
int PointerInput(MouseEvent *e, int *key);
