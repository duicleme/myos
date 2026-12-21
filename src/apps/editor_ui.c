#include "editor.h"
#include "font.h"
#include "graphics.h"
#include "scrollbar.h"

#define E ed
static VDrag editorDrag;
static VBar editorBar;
static int manualView, manualTop, manualCaret, manualSize;
static int rowStarts[4097], indexedRows, lastTop;

static int editorLayout(int w, int s, int z, int visible)
{
    int cols = (w - 12 * s) / (6 * z);
    E.viewCols = cols > 0 ? cols : 1;
    int p = E.bom;
    for (int i = 0; i < visible; i++) {
        p = EditorRowNext(p);
        if (p < 0) {
            indexedRows = 0;
            lastTop = E.bom;
            return E.viewCols;
        }
    }
    cols = (w - 22 * s) / (6 * z);
    E.viewCols = cols > 0 ? cols : 1;
    indexedRows = 0;
    if (E.n <= 65536) {
        for (p = E.bom; p >= 0 && indexedRows < 4097; p = EditorRowNext(p))
            rowStarts[indexedRows++] = p;
        if (p >= 0)
            indexedRows = 0;
    }
    if (indexedRows)
        lastTop = rowStarts[indexedRows - visible];
    else {
        lastTop = EditorRow(E.n);
        for (int i = 1; i < visible; i++) {
            int prior = EditorRowPrior(lastTop);
            if (prior < 0)
                break;
            lastTop = prior;
        }
    }
    return E.viewCols;
}

static int editorOffset(void)
{
    if (!indexedRows)
        return E.top - E.bom;
    int i = 0;
    while (i + 1 < indexedRows && rowStarts[i + 1] <= E.top)
        i++;
    return i;
}

static void text(const Framebuffer *f, int x, int y, int s, unsigned rgb, const char *msg, int n)
{
    FontStyle st = {(unsigned)s, GfxRGB(f, rgb), 0, 0};
    if (n > 0)
        FontText(f, x, y, msg, (unsigned)n, st);
}

static char *num(char *p, int n)
{
    *p = 0;
    do {
        *--p = (char)('0' + n % 10);
        n /= 10;
    } while (n);
    return p;
}

static int scale(int s)
{
    return s + E.zoom > 0 ? s + E.zoom : 1;
}

static int rows(int h, int s)
{
    int n = (h - 32 * s) / (11 * scale(s));
    return n > 0 ? n : 1;
}

static int dialog(Button *b, int w, int h, int s)
{
    int x = (w - 126 * s) / 2, y = (h + 17 * s) / 2;
    Button a = {{x, y, 34 * s, 15 * s}, "Save", E.modal == ED_NAME ? ED_OK : ED_SAVE, 1, 0};
    Button d = {{x + 36 * s, y, 46 * s, 15 * s}, "Discard", ED_DISCARD, 1, 0};
    Button c = {{x + 84 * s, y, 42 * s, 15 * s}, "Cancel", ED_CANCEL, 1, 0};
    b[0] = a;
    b[1] = c;
    b[2] = d;
    return E.modal == ED_NAME ? 2 : 3;
}

static void dropdown(int tab, int w, int h, int s)
{
    static const char *labels[] = {"New       Ctrl+N",
                                   "Open      Ctrl+O",
                                   "Save      Ctrl+S",
                                   "Save As",
                                   "Close     Ctrl+W",
                                   "Undo      Ctrl+Z",
                                   "Cut       Ctrl+X",
                                   "Copy      Ctrl+C",
                                   "Paste     Ctrl+V",
                                   "Select all Ctrl+A",
                                   "Small",
                                   "Normal",
                                   "Large"};
    int first = tab == 1 ? 1 : tab == 2 ? 6 : 11, n = tab == 3 ? 4 : 5;
    for (int i = 0; i < n; i++) {
        int id = tab == 3 && i == 3 ? ED_WRAP : first + i;
        MenuItem a = {id == ED_WRAP ? "Line wrap" : labels[id - 1], id,
                      id == ED_UNDO                   ? E.canUndo
                      : id == ED_PASTE                ? E.clipN != 0
                      : id == ED_CUT || id == ED_COPY ? E.pos != E.anchor
                                                      : 1,
                      tab == 3 && (id == ED_WRAP ? E.wrap : id == ED_NORMAL + E.zoom)};
        E.menu.items[i] = a;
    }
    E.tab = tab;
    int z = s;
    while (z > 1 && (139 * z > w || (n * 18 + 6) * z > h))
        z--;
    MenuOpen(&E.menu, (tab - 1) * 39 * s, 17 * s, w, h, z, n);
}

void EditorPaint(Window *win, const Framebuffer *f)
{
    int w = f->width, h = f->height, s = win->scale, z = scale(s), r = rows(h, s);
    int cols = editorLayout(w, s, z, r);
    if (E.top != manualTop || E.pos != manualCaret || E.n != manualSize)
        manualView = 0;
    int line = EditorLine(E.pos), col = EditorColumn(line, E.pos), ln = 1;
    for (int i = E.bom; i < line; i++) {
        if (E.data[i] == '\r') {
            ln++;
            if (i + 1 < line && E.data[i + 1] == '\n')
                i++;
        } else if (E.data[i] == '\n')
            ln++;
    }
    int caretRow = EditorRow(E.pos), visualCol = EditorColumn(caretRow, E.pos);
    E.top = EditorRow(E.top);
    if (!manualView) {
        if (E.top > caretRow)
            E.top = caretRow;
        int first = caretRow;
        for (int i = 1; i < r && first > E.top; i++) {
            int prev = EditorRowPrior(first);
            if (prev < 0)
                break;
            first = prev;
        }
        E.top = first;
    }
    if (E.top > lastTop)
        E.top = lastTop;
    int start = E.top;
    int span = indexedRows ? r : E.n - lastTop + 1;
    editorBar = vMake(w, 17 * s, h - 13 * s, s, indexedRows ? indexedRows : E.n - E.bom + 1, span,
                      editorOffset());
    if (E.wrap)
        E.left = 0;
    else {
        if (visualCol < E.left)
            E.left = visualCol;
        if (visualCol >= E.left + cols)
            E.left = visualCol - cols + 1;
    }
    GfxFill(f, 0, 0, w, h, GfxRGB(f, 0x0e2033));
    GfxFill(f, 0, 0, w, 17 * s, GfxRGB(f, 0x213951));
    for (int i = 0; i < 3; i++) {
        if (E.tab == i + 1)
            GfxFill(f, i * 39 * s, 0, 39 * s, 17 * s, GfxRGB(f, 0x375471));
        text(f, (7 + 39 * i) * s, 5 * s, s, 0xffffff,
             i == 0   ? "File"
             : i == 1 ? "Edit"
                      : "View",
             4);
    }
    int cap = (w / s - 134) / 6, k = 0;
    while (E.path[k])
        k++;
    if (cap > 0)
        text(f, 129 * s, 5 * s, s, 0x83e5d2, k ? E.path + (k > cap ? k - cap : 0) : "Untitled",
             cap);
    if (E.dirty)
        text(f, 118 * s, 5 * s, s, 0xffbe74, "*", 1);
    int lo = E.anchor < E.pos ? E.anchor : E.pos, hi = E.anchor > E.pos ? E.anchor : E.pos;
    FontStyle st = {(unsigned)z, GfxRGB(f, 0xe3eefb), 0, 0};
    for (int j = 0; j < r; j++) {
        int y = 19 * s + j * 11 * z, end = EditorRowEnd(start);
        if (start == caretRow)
            GfxFill(f, 0, y, w, 11 * z, GfxRGB(f, 0x172f48));
        int i = EditorAt(start, E.left);
        for (int c = 0; i < end && c < cols; c++, i = EditorForward(i)) {
            int x = 6 * s + c * 6 * z;
            if (i >= lo && i < hi)
                GfxFill(f, x, y, 6 * z, 11 * z, GfxRGB(f, 0x326789));
            FontChar(f, x, y + 2 * z, (unsigned char)EditorGlyph(i), st);
        }
        if (start == caretRow && win->active)
            GfxFill(f, 6 * s + (visualCol - E.left) * 6 * z, y + z, s, 9 * z, GfxRGB(f, 0x65ead1));
        int next = EditorRowNext(start);
        if (next < 0)
            break;
        start = next;
    }
    vDraw(f, editorBar, &editorDrag);
    GfxFill(f, 0, h - 13 * s, w, 13 * s, GfxRGB(f, 0x213951));
    char buf[12];
    if (E.msg)
        text(f, 4 * s, h - 10 * s, s, 0xffc47e, E.msg, (w / s - (w >= 220 * s ? 54 : 8)) / 6);
    else {
        text(f, 4 * s, h - 10 * s, s, 0x65ead1, "Ln", 2);
        text(f, 20 * s, h - 10 * s, s, 0xffffff, num(buf + 11, ln), 7);
        text(f, 66 * s, h - 10 * s, s, 0x65ead1, "Col", 3);
        text(f, 89 * s, h - 10 * s, s, 0xffffff, num(buf + 11, col + 1), 7);
        text(f, 136 * s, h - 10 * s, s, 0xffc47e,
             E.dirty ? "Modified"
             : E.bom ? "UTF-8 BOM"
                     : "UTF-8",
             (w / s - (w >= 220 * s ? 186 : 138)) / 6);
    }
    if (w >= 220 * s)
        text(f, w - 47 * s, h - 10 * s, s, E.caps ? 0x65ead1 : 0x9cb8cd, E.caps ? "CAPS ON" : "abc",
             7);
    if (E.tab)
        MenuPaint(f, &E.menu);
    if (E.modal) {
        int width = w < 248 * s ? w : 248 * s, x = (w - width) / 2, y = (h - 53 * s) / 2;
        GfxFill(f, x, y, width, 53 * s, GfxRGB(f, 0x203a54));
        GfxRect(f, x, y, width, 53 * s, GfxRGB(f, 0x65ead1));
        text(f, x + 4 * s, y + 5 * s, s, 0xffffff,
             E.modal == ED_ASK ? "Save changes?"
             : E.path[0]       ? "Save As / same folder"
                               : "Save As / root",
             20);
        if (E.modal == ED_NAME) {
            GfxFill(f, x + 5 * s, y + 15 * s, width - 10 * s, 15 * s, GfxRGB(f, 0x0c1d31));
            GfxRect(f, x + 5 * s, y + 15 * s, width - 10 * s, 15 * s, GfxRGB(f, 0x65ead1));
            int visible = (width / s - 19) / 6;
            if (visible < 1)
                visible = 1;
            int skip = E.namePos >= visible ? E.namePos - visible + 1 : 0;
            text(f, x + 9 * s, y + 19 * s, s, 0xffffff, E.input + skip, visible);

            if (win->active)
                GfxFill(f, x + (9 + 6 * (E.namePos - skip)) * s, y + 18 * s, s, 9 * s,
                        GfxRGB(f, 0x65ead1));
            if (E.msg) {
                GfxFill(f, x + 2 * s, y + 2 * s, width - 4 * s, 11 * s, GfxRGB(f, 0x203a54));
                text(f, x + 5 * s, y + 4 * s, s, 0xffbf82, E.msg, width / (6 * s) - 2);
            } else if (!E.typed && width >= 206 * s)
                text(f, x + 129 * s, y + 19 * s, s, 0x90aeca, "Default .TXT", 12);
        } else
            text(f, x + 4 * s, y + 19 * s, s, 0xffc47e, E.msg ? E.msg : "Discard loses edits",
                 width / (6 * s) - 2);
        Button b[3];
        int n = dialog(b, w, h, s);
        for (int i = 0; i < n; i++)
            ButtonPaint(f, s, b + i, &E.buttons);
    }
}

void EditorEvent(Window *win, WmEvent e, int down)
{
    int s = win->scale, w = win->box.w - 4 * s, h = win->box.h - 21 * s, z = scale(s);
    E.viewCols = (w - (editorBar.limit ? 22 : 12) * s) / (6 * z);
    if (E.viewCols < 1)
        E.viewCols = 1;
    if (!E.drag)
        editorDrag.held = 0;
    if (!E.tab && !E.modal) {
        int off = editorOffset();
        if (vInput(editorBar, &editorDrag, e, &off)) {
            E.top = indexedRows ? rowStarts[off] : EditorRow(E.bom + off);
            E.drag = editorDrag.held ? 2 : 0;
            manualView = 1;
            manualTop = E.top;
            manualCaret = E.pos;
            manualSize = E.n;
            return;
        }
    }
    if (e.type == WM_KEY || e.type == WM_DOWN)
        manualView = 0;
    if (e.type == WM_BLUR || e.type == WM_MIN || e.type == WM_RESIZE || e.type == WM_MAX ||
        e.type == WM_RESTORE) {
        E.drag = E.tab = 0;
        E.buttons = (ButtonState){0};
        return;
    }
    if (e.type == WM_KEY) {
        int k = e.detail & 255;
        if (E.modal) {
            EditorKey(e.detail, rows(h, s));
            return;
        }
        if (E.tab) {
            if (k == 1)
                E.tab = 0;
            if (k == 72 || k == 80)
                MenuStep(&E.menu, k == 72 ? -1 : 1);
            if (k == 28 && MenuSelect(&E.menu))
                EditorAction(MenuSelect(&E.menu));
        } else
            EditorKey(e.detail, rows(h, s));
        return;
    }
    if (e.type != WM_DOWN && e.type != WM_UP && e.type != WM_MOTION)
        return;
    if (E.modal) {
        if (E.modal == ED_NAME && e.type == WM_DOWN) {
            int width = w < 248 * s ? w : 248 * s, x = (w - width) / 2, y = (h - 53 * s) / 2;
            if (e.y >= y + 15 * s && e.y < y + 30 * s && e.x >= x + 5 * s &&
                e.x < x + width - 5 * s) {
                int visible = (width / s - 19) / 6;
                if (visible < 1)
                    visible = 1;
                int at = (e.x - x - 6 * s) / (6 * s) +
                         (E.namePos >= visible ? E.namePos - visible + 1 : 0);
                E.namePos = at < 0 ? 0 : at > E.typed ? E.typed : at;
            }
        }
        Button b[3];
        int n = dialog(b, w, h, s);
        int id = ButtonPointer(&E.buttons, b, n, e.x, e.y, down);
        if (id)
            EditorAction(id);
        return;
    }
    if (e.type == WM_DOWN && e.x >= 0 && e.x < 117 * s && e.y >= 0 && e.y < 17 * s) {
        int tab = e.x / (39 * s) + 1;
        if (E.tab == tab)
            E.tab = 0;
        else
            dropdown(tab, w, h, s);
        return;
    }
    if (E.tab) {
        if (e.type == WM_DOWN && !Inside(E.menu.box, e.x, e.y)) {
            E.tab = 0;
            return;
        }
        int id = MenuPointer(&E.menu, e.x, e.y, down);
        if (id)
            EditorAction(id);
        return;
    }
    if (e.type == WM_UP)
        E.drag = 0;
    if (e.type == WM_DOWN)
        E.drag = e.y >= 17 * s && e.y < h - 13 * s;
    if (E.drag) {
        int p = E.top, row = (e.y - 19 * s) / (11 * z), col = (e.x - 4 * s) / (6 * z);
        while (row-- > 0) {
            int next = EditorRowNext(p);
            if (next < 0) {
                p = E.n;
                break;
            }
            p = next;
        }
        E.pos = EditorRowAt(p, E.left + (col > 0 ? col : 0));
        if (e.type == WM_DOWN)
            E.anchor = E.pos;
    }
}
