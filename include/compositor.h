#pragma once
#include "wm.h"
void Invalidate(Wm *m, Rect r);
void Present(Wm *m);
#include "cursor.h"
void PresentPointer(Wm *m, Cursor *c);
