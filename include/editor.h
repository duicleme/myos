#pragma once
#include "ui.h"
#include "wm.h"
#include "editor_limits.h"

enum {
    ED_NEW = 1,
    ED_OPEN,
    ED_SAVE,
    ED_AS,
    ED_CLOSE,
    ED_UNDO,
    ED_CUT,
    ED_COPY,
    ED_PASTE,
    ED_ALL,
    ED_SMALL,
    ED_NORMAL,
    ED_LARGE,
    ED_LOAD,
    ED_QUIT,
    ED_WRAP
};

enum { ED_ASK = 20, ED_NAME, ED_DISCARD, ED_CANCEL, ED_OK };

typedef struct {
    char data[ED_MAX + 1], original[ED_MAX + 1], undo[ED_MAX + 1], clip[ED_MAX + 1];
    char path[1024], pending[1024], input[256];
    int n, pos, anchor, oldN, oldPos, clipN, origN, dirty, canUndo, top, left, zoom;
    int modal, after, result, tab, drag, typed, namePos, caps;
    int bom, newline, wrap, viewCols;
    Menu menu;
    ButtonState buttons;
    const char *msg;
} Editor;
#ifdef EDITOR_APP
extern Editor *localEditor;
#define ed (*localEditor)
#else
extern Editor ed;
#endif
void EditorStart(void);
void EditorAction(int id);
void EditorLoad(const char *path);
void EditorKey(int key, int rows);
void EditorPaint(Window *w, const Framebuffer *f);
void EditorEvent(Window *w, WmEvent e, int down);
int EditorLine(int pos);
int EditorAt(int start, int col);
int EditorNext(int start);
int EditorPrior(int pos);
int EditorForward(int pos);
int EditorColumn(int start, int pos);
int EditorRow(int pos);
int EditorRowNext(int start);
int EditorRowPrior(int start);
int EditorRowEnd(int start);
int EditorRowAt(int start, int col);
unsigned EditorGlyph(int pos);

const char *EditorRead(const char *path, char *out, int *length);
const char *EditorWrite(const char *path, const char *original, int oldN, const char *text, int n);
int EditorDiskChanged(void);
