#ifdef EDITOR_HOST
#include "editor_host.h"
#include "app/editor_ipc.h"
#endif
#include "desktop_char.h"
#include "editor.h"
#include "utf8.h"
#ifndef EDITOR_APP
Editor ed;
#endif
#define E ed

static void copy(char *to, const char *from)
{
    while ((*to++ = *from++) != 0) {
    }
}

static void clean(void)
{
    E.dirty = 0;
    E.origN = E.n;
    copy(E.original, E.data);
}

void EditorStart(void)
{
    for (unsigned i = 0; i < sizeof ed; i++)
        ((unsigned char *)&ed)[i] = 0;
    E.msg = "Ctrl+O Open   Ctrl+S Save";
    E.wrap = 1;
    E.viewCols = 80;
#ifdef EDITOR_HOST
    EditorInvoke(APP_INIT, 0, 0);
#endif
}

// Positions are UTF-8 byte offsets, but movement, selection and columns
// operate on whole Unicode scalars. CRLF is one logical line break.
static int lineBreak(int p)
{
    return p < E.n && (E.data[p] == '\r' || E.data[p] == '\n');
}

static int boundary(int p)
{
    if (p < E.bom)
        return E.bom;
    if (p > E.n)
        p = E.n;
    while (p > E.bom && p < E.n && ((unsigned char)E.data[p] & 0xc0) == 0x80)
        p--;
    if (p > E.bom && p < E.n && E.data[p] == '\n' && E.data[p - 1] == '\r')
        p--;
    return p;
}

int EditorForward(int p)
{
    p = boundary(p);
    if (p >= E.n)
        return E.n;
    if (E.data[p] == '\r' && p + 1 < E.n && E.data[p + 1] == '\n')
        return p + 2;
    unsigned c;
    int n = Utf8Decode((const unsigned char *)E.data + p, (unsigned)(E.n - p), &c);
    return p + (n ? n : 1);
}

int EditorPrior(int p)
{
    p = boundary(p);
    if (p <= E.bom)
        return E.bom;
    return boundary(p - 1);
}

unsigned EditorGlyph(int p)
{
    unsigned c;
    if (p >= E.n || !Utf8Decode((const unsigned char *)E.data + p, (unsigned)(E.n - p), &c))
        return '?';
    if (c == 9)
        return ' ';
    return c >= 32 && c <= 126 ? c : '?';
}

int EditorLine(int p)
{
    p = boundary(p);
    while (p > E.bom && E.data[p - 1] != '\n' && E.data[p - 1] != '\r')
        p--;
    return p;
}

int EditorAt(int p, int col)
{
    p = boundary(p);
    while (p < E.n && col-- > 0 && !lineBreak(p))
        p = EditorForward(p);
    return p;
}

int EditorColumn(int start, int p)
{
    int col = 0;
    while (start < p && !lineBreak(start)) {
        start = EditorForward(start);
        col++;
    }
    return col;
}

int EditorNext(int p)
{
    return EditorForward(EditorAt(p, ED_MAX));
}

static int rowCols(void)
{
    return E.viewCols > 0 ? E.viewCols : 1;
}

int EditorRow(int p)
{
    p = boundary(p);
    int start = EditorLine(p);
    if (!E.wrap)
        return start;
    int col = 0, row = start;
    while (start < p) {
        start = EditorForward(start);
        if (++col == rowCols()) {
            row = start;
            col = 0;
        }
    }
    return row;
}

int EditorRowEnd(int start)
{
    return EditorAt(start, E.wrap ? rowCols() : ED_MAX);
}

// -1 = no more visual rows. An exact-width line may have an empty final
// visual row so the caret at its logical end is always visible.
int EditorRowNext(int start)
{
    if (start >= E.n)
        return -1;
    int end = EditorRowEnd(start);
    if (E.wrap && EditorColumn(start, end) == rowCols())
        return end;
    if (end == E.n)
        return -1;
    return EditorForward(end);
}

int EditorRowPrior(int start)
{
    if (start <= E.bom)
        return -1;
    if (!E.wrap)
        return EditorLine(EditorPrior(start));
    // Step backwards at most one wrapped row instead of rescanning a
    // multi-megabyte logical line for every screen row.
    int p = start;
    for (int i = 0; i < rowCols(); i++) {
        if (p <= E.bom || E.data[p - 1] == '\n' || E.data[p - 1] == '\r')
            return i ? p : EditorRow(EditorPrior(p));
        p = EditorPrior(p);
    }
    return p;
}

int EditorRowAt(int start, int col)
{
    if (E.wrap && col >= rowCols())
        col = rowCols() - 1;
    if (col < 0)
        col = 0;
    return EditorAt(start, col);
}

static int newlineType(void)
{
    for (int i = E.bom; i < E.n; i++) {
        if (E.data[i] == '\n')
            return 1;
        if (E.data[i] == '\r')
            return i + 1 < E.n && E.data[i + 1] == '\n' ? 0 : 2;
    }
    return 0;
}

static void change(const char *insert, int size)
{
    int a = E.anchor, b = E.pos;
    if (a > b) {
        int t = a;
        a = b;
        b = t;
    }
    if (size == 0 && a == b)
        return;
    if (E.n - (b - a) + size > ED_MAX) {
        E.msg = "8 MiB limit";
        return;
    }
    copy(E.undo, E.data);
    E.oldN = E.n;
    E.oldPos = E.pos;
    E.canUndo = 1;
    int diff = size - (b - a);
    if (diff > 0) {
        for (int i = E.n; i >= b; i--)
            E.data[i + diff] = E.data[i];
    }
    if (diff < 0) {
        for (int i = b; i <= E.n; i++)
            E.data[i + diff] = E.data[i];
    }
    for (int i = 0; i < size; i++)
        E.data[a + i] = insert[i];
    E.n += diff;
    E.pos = a + size;
    if (E.pos > E.bom && E.pos < E.n && E.data[E.pos] == '\n' && E.data[E.pos - 1] == '\r')
        E.pos++;
    E.anchor = E.pos;
    E.dirty = 1;
    E.msg = 0;
    if (E.top > a)
        E.top = a;
}

static void run(int id)
{
    E.modal = E.after = 0;
    if (id == ED_LOAD || id == ED_NEW) {
        if (id == ED_LOAD) {
            E.msg = EditorRead(E.pending, E.data, &E.n);
            if (E.msg)
                return;
            copy(E.path, E.pending);
        } else {
            E.n = 0;
            E.path[0] = E.data[0] = 0;
        }
        E.bom = Utf8HasBom((const unsigned char *)E.data, (unsigned)E.n) ? 3 : 0;
        E.newline = newlineType();
        E.top = E.pos = E.anchor = E.bom;
        E.left = E.canUndo = 0;
        clean();
        E.msg = 0;
    } else if (id == ED_CLOSE || id == ED_QUIT || id == ED_OPEN)
        E.result = id;
}

static void save(int as)
{
    char path[1024];
    int start = 1;
    path[0] = '/';
    for (int i = 0; E.path[i]; i++) {
        path[i] = E.path[i];
        if (path[i] == '/')
            start = i + 1;
    }
    if (as) {
        if (!E.typed) {
            E.msg = "Enter a name";
            return;
        }
        int dots = 0;
        for (int i = 0; E.input[i]; i++)
            if (E.input[i] == '.')
                dots++;
        if ((!dots && E.typed > 251) || start + E.typed + (dots ? 0 : 4) >= 1024) {
            E.msg = "Name or path too long";
            return;
        }
        copy(path + start, E.input);
        if (!dots)
            copy(path + start + E.typed, ".TXT");
    } else
        copy(path, E.path);
    E.msg = EditorWrite(path, E.original, as ? -1 : E.origN, E.data, E.n);
    if (E.msg)
        return;
    copy(E.path, path);
    clean();
    E.msg = "Saved";
    run(E.after);
}

void EditorAction(int id)
{
#ifdef EDITOR_HOST
    if (EditorInvoke(APP_ACTION, id, 0))
        return;
#endif
    E.tab = 0;
    E.msg = 0;
    if (id == ED_CANCEL) {
        E.modal = E.after = 0;
        return;
    }
    if (id == ED_DISCARD) {
        run(E.after);
        return;
    }
    if (id == ED_OK) {
        save(1);
        return;
    }
    if (id == ED_NEW || id == ED_LOAD || id == ED_CLOSE || id == ED_QUIT) {
        if (E.dirty) {
            E.modal = ED_ASK;
            E.after = id;
            return;
        }
        run(id);
        return;
    }
    if (id == ED_OPEN) {
        E.result = id;
        return;
    }
    if (id == ED_AS || (id == ED_SAVE && !E.path[0])) {
        E.modal = ED_NAME;
        E.input[0] = 0;
        E.typed = E.namePos = 0;
        E.buttons = (ButtonState){0};
        return;
    }
    if (id == ED_SAVE) {
        save(0);
        return;
    }
    if (id == ED_ALL) {
        E.anchor = E.bom;
        E.pos = E.n;
    }
    if (id == ED_COPY || id == ED_CUT) {
        int a = E.pos, b = E.anchor;
        if (a > b) {
            int t = a;
            a = b;
            b = t;
        }
        if (a == b)
            return;
        E.clipN = b - a;
        for (int i = a; i < b; i++)
            E.clip[i - a] = E.data[i];
        if (id == ED_CUT)
            change("", 0);
        else
            E.msg = "Copied";
    }
    if (id == ED_PASTE && E.clipN)
        change(E.clip, E.clipN);
    if (id == ED_UNDO && E.canUndo) {
        copy(E.data, E.undo);
        E.n = E.oldN;
        E.anchor = E.pos = E.oldPos;
        E.top = E.bom;
        E.canUndo = 0;
        E.dirty = E.n != E.origN;
        for (int i = 0; i < E.n && !E.dirty; i++)
            if (E.data[i] != E.original[i])
                E.dirty = 1;
    }
    if (id >= ED_SMALL && id <= ED_LARGE)
        E.zoom = id - ED_NORMAL;
    if (id == ED_WRAP) {
        E.wrap = !E.wrap;
        E.left = 0;
        E.top = EditorRow(E.pos);
    }
}

void EditorLoad(const char *path)
{
    for (int i = 0; path[i]; i++)
        if (i >= 1023) {
            E.msg = "Path too long";
            return;
        }
    copy(E.pending, path);
    EditorAction(ED_LOAD);
}

void EditorKey(int key, int rows)
{
#ifdef EDITOR_HOST
    if (EditorInvoke(APP_KEY, key, rows))
        return;
#endif
    int k = key & 255, shift = key & 256, ctrl = key & 512;
    E.caps = (key & 1024) != 0;
    if (k == 58)
        return;
    char c = DesktopChar(key);
    if (k == 1) {
        EditorAction(ED_CANCEL);
        return;
    }
    if (E.modal) {
        if (k == 28) {
            EditorAction(E.modal == ED_NAME ? ED_OK : ED_SAVE);
            return;
        }
        if (E.modal == ED_NAME) {

            E.msg = 0;
            if (k == 75) {
                if (E.namePos)
                    E.namePos--;
                return;
            }
            if (k == 77) {
                if (E.namePos < E.typed)
                    E.namePos++;
                return;
            }
            if (k == 71) {
                E.namePos = 0;
                return;
            }
            if (k == 79) {
                E.namePos = E.typed;
                return;
            }
            if (k == 14 || k == 83) {
                if (k == 14) {
                    if (!E.namePos)
                        return;
                    E.namePos--;
                }
                if (E.namePos < E.typed) {
                    for (int i = E.namePos; i < E.typed; i++)
                        E.input[i] = E.input[i + 1];
                    E.typed--;
                }
                return;
            }
            if (!c || ctrl)
                return;
            if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                  c == '-' || c == '_' || c == ' ' || c == '(' || c == ')' || c == '.')) {
                E.msg = "Use A-Z 0-9 - _ .";
                return;
            }
            if (E.typed >= 255) {
                E.msg = "255 character limit";
                return;
            }
            for (int i = E.typed; i >= E.namePos; i--)
                E.input[i + 1] = E.input[i];
            E.input[E.namePos++] = c;
            E.typed++;
        }
        return;
    }
    if (ctrl) {
        int a = k == 31   ? ((key & 256) ? ED_AS : ED_SAVE)
                : k == 49 ? ED_NEW
                : k == 24 ? ED_OPEN
                : k == 30 ? ED_ALL
                : k == 44 ? ED_UNDO
                : k == 45 ? ED_CUT
                : k == 46 ? ED_COPY
                : k == 47 ? ED_PASTE
                : k == 17 ? ED_CLOSE
                          : 0;
        if (a)
            EditorAction(a);
        return;
    }
    E.msg = 0;
    int p = E.pos, start = EditorLine(p);
    if (k == 75)
        p = EditorPrior(p);
    else if (k == 77)
        p = EditorForward(p);
    else if (k == 71)
        p = start;
    else if (k == 79)
        p = EditorAt(start, ED_MAX);
    else if (k == 72 || k == 80 || k == 73 || k == 81) {
        int up = k == 72 || k == 73;
        int row = EditorRow(p), col = EditorColumn(row, p);
        for (int i = 0; i < ((k == 73 || k == 81) ? rows : 1); i++) {
            int next = up ? EditorRowPrior(row) : EditorRowNext(row);
            if (next < 0)
                break;
            row = next;
        }
        p = EditorRowAt(row, col);
    } else if (k == 14 || k == 83) {
        if (E.anchor == p)
            E.anchor = k == 14 ? EditorPrior(p) : EditorForward(p);
        change("", 0);
        return;
    } else if (k == 28) {
        if (E.newline == 1)
            change("\n", 1);
        else if (E.newline == 2)
            change("\r", 1);
        else
            change("\r\n", 2);
        return;
    } else if (k == 15) {
        change("    ", 4);
        return;
    } else if (c) {
        change(&c, 1);
        return;
    } else
        return;
    E.pos = p;
    if (!shift)
        E.anchor = p;
}
