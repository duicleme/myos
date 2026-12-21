#include "desktop_char.h"
#include "sound.h"
#include "player.h"
#include "explorer.h"
#include "fat32.h"
#include "ui.h"
#include "graphics.h"
#include "font.h"
#include "utf8.h"
#include "scrollbar.h"

static VDrag filesDrag;
static int browseOnly;

enum { ROOT = 1, UP, OPEN, REFRESH, PREV, NEXT };

typedef struct {
    unsigned dir;
    int index;
    char name[256];
} Level;

static Level stack[33];

// Navigation entries are never sorted or written to disk.
enum { HERE = 0, PARENT = 1, FIRST_ITEM = 2 };

static FatItem entries[FAT_BROWSER_LIMIT + FIRST_ITEM] = {{".", 0, 0, 1}, {"..", 0, 0, 1}};
static char request[1024];
static int requested;
static int depth, count, more, top, len, detail, pressed;
static unsigned char bytes[512];
static ButtonState state;
static FatItem clip;
static unsigned clipDir;
static int modal, clipMode, used, replaceName, caret;
static char input[256];
static const char *notice;
static void dialogPaint(const Framebuffer *, int, int, int);
static int dialogEvent(WmEvent, int, int, int, int);
#define indexNow stack[depth].index

static void preview(void)
{
    len = 0;
    if (count > 0 && !entries[indexNow].folder)
        len = FatPreview(entries + indexNow, bytes);
}

static void reload(void)
{
    filesDrag.held = browseOnly = 0;
    detail = top = 0;
    count = FatBrowse(stack[depth].dir, entries + FIRST_ITEM, &more);
    if (count >= 0)
        count += FIRST_ITEM;
    if (indexNow >= count)
        indexNow = count > FIRST_ITEM ? FIRST_ITEM : HERE;
    preview();
}

int FilesPath(char path[1024])
{
    int n = 0;
    path[n++] = '/';
    for (int i = 1; i <= depth; i++) {
        if (i > 1) {
            if (n >= 1023)
                return 0;
            path[n++] = '/';
        }
        for (int j = 0; stack[i].name[j]; j++) {
            if (n >= 1023)
                return 0;
            path[n++] = stack[i].name[j];
        }
    }
    path[n] = 0;
    return 1;
}

void FilesStart(void)
{
    ButtonState empty = {0};
    state = empty;
    pressed = -1;
    modal = clipMode = 0;
    notice = 0;
    depth = 0;
    stack[0].dir = 2;
    indexNow = FIRST_ITEM;
    reload();
}

static int rows(int h)
{
    return h >= 73 ? (h - 57) / 16 : 1;
}

static int canOpen(void)
{
    return count > 0 && (indexNow < FIRST_ITEM || !entries[indexNow].folder || depth < 32);
}

static int textExtension(const char *name)
{
    static const char *types[] = {"txt", "html", "htm", "css", "js",  "json", "xml", "md",
                                  "csv", "log",  "ini", "cfg", "c",   "h",    "cpp", "hpp",
                                  "asm", "cmd",  "bat", "py",  "svg", "yml",  "yaml"};
    const char *ext = 0;
    for (const char *p = name; *p; p++)
        if (*p == '.')
            ext = p + 1;
    if (!ext || !*ext)
        return 0;
    for (unsigned i = 0; i < sizeof types / sizeof types[0]; i++) {
        const char *a = ext, *b = types[i];
        while (*a && *b) {
            unsigned c = (unsigned char)*a;
            if (c >= 'A' && c <= 'Z')
                c += 32;
            if (c != (unsigned char)*b)
                break;
            a++;
            b++;
        }
        if (!*a && !*b)
            return 1;
    }
    return 0;
}

static void perform(int id, int page)
{
    if (id == ROOT) {
        depth = 0;
        indexNow = FIRST_ITEM;
        reload();
    }
    if (id == REFRESH)
        reload();
    if (id == UP) {
        if (detail)
            detail = 0;
        else if (depth) {
            depth--;
            reload();
        }
    }
    if (id == OPEN && canOpen()) {
        if (indexNow == HERE) {
            reload();
            notice = "Refreshed";
            return;
        }
        if (indexNow == PARENT) {
            if (depth) {
                depth--;
                reload();
            } else
                notice = "At root";
            return;
        }
        FatItem *a = entries + indexNow;
        if (!a->folder) {
            int k = 0;
            while (a->name[k])
                k++;
            int wav = k >= 4 && a->name[k - 4] == '.' && (a->name[k - 3] | 32) == 'w' &&
                      (a->name[k - 2] | 32) == 'a' && (a->name[k - 1] | 32) == 'v';
            int mp3 = k >= 4 && a->name[k - 4] == '.' && (a->name[k - 3] | 32) == 'm' &&
                      (a->name[k - 2] | 32) == 'p' && a->name[k - 1] == '3';
            if (wav || mp3 || VideoPath(a->name) || textExtension(a->name)) {
                int p = 0;
                request[p++] = '/';
                for (int i = 1; i <= depth; i++) {
                    for (int j = 0; stack[i].name[j]; j++) {
                        if (p >= 1022) {
                            notice = "Path too long";
                            return;
                        }
                        request[p++] = stack[i].name[j];
                    }
                    request[p++] = '/';
                }
                if (p + k >= 1024) {
                    notice = "Path too long";
                    return;
                }
                for (int j = 0; j <= k; j++)
                    request[p++] = a->name[j];
                if (VideoPath(a->name)) {
                    VideoQueue(request);
                    return;
                }
                if (wav || mp3) {
                    notice = SoundPlay(request);
                    return;
                }
                requested = 1;
            } else
                detail = !detail;
            return;
        }
        depth++;
        stack[depth].dir = a->cluster;
        indexNow = FIRST_ITEM;
        for (int i = 0; i < 256; i++)
            stack[depth].name[i] = a->name[i];
        reload();
    }
    if ((id == NEXT || id == PREV) && count > 0) {
        indexNow += id == NEXT ? page : -page;
        if (indexNow < 0)
            indexNow = 0;
        if (indexNow >= count)
            indexNow = count - 1;
        detail = 0;
        preview();
    }
}

static int toolbar(Button *b, int w, int s, int page)
{
    int small = w < 240;
    const char *labels[] = {"Home", "Up", detail ? "List" : "Open", small ? "F5" : "Refresh",
                            "<",    ">"};
    int enabled[] = {1, depth || detail, canOpen(), 1, indexNow > 0, indexNow + page < count};
    int x = 1;
    for (int i = 0; i < 6; i++) {
        int width = i >= 4 ? 14 : small ? (i == 1 || i == 3 ? 17 : 29) : i == 3 ? 50 : 38;
        Button item = {{x * s, 2 * s, width * s, 15 * s}, labels[i], i + 1, enabled[i], 0};
        b[i] = item;
        x += width + 1;
    }
    return x;
}

static int split(int w)
{
    return w >= 300 ? w * 55 / 100 : w;
}

static void txt(const Framebuffer *f, int s, int x, int y, unsigned color, const char *str, int cap)
{
    FontStyle st = {(unsigned)s, GfxRGB(f, color), 0, 0};
    if (cap > 0)
        FontText(f, x * s, y * s, str, (unsigned)cap, st);
}

static void fill(const Framebuffer *f, int s, int x, int y, int w, int h, unsigned color)
{
    GfxFill(f, x * s, y * s, w * s, h * s, GfxRGB(f, color));
}

static char *decimal(char *end, unsigned n)
{
    *end = 0;
    do {
        *--end = (char)('0' + n % 10);
        n /= 10;
    } while (n);
    return end;
}

static void info(const Framebuffer *f, int s, int x, int w, int h)
{
    FatItem *a = entries + indexNow;
    int cap = (w - 12) / 6;
    char num[12];
    fill(f, s, x, 32, w, h - 45, 0x102237);
    txt(f, s, x + 6, 37, 0x65ead1, a->name, cap);
    if (h < 72)
        return;
    if (indexNow < FIRST_ITEM) {
        txt(f, s, x + 6, 52, 0xffc374,
            indexNow == HERE ? "Refresh"
            : depth          ? "Parent folder"
                             : "Root folder",
            cap);
        return;
    }
    if (a->folder) {
        txt(f, s, x + 6, 52, 0xffc374, "Folder", cap);
        if (h >= 91)
            txt(f, s, x + 6, 68, 0xb8cee3, depth == 32 ? "Depth limit" : "Enter to open", cap);
        return;
    }
    txt(f, s, x + 6, 52, 0xffc374, decimal(num + 11, a->size), 10);
    txt(f, s, x + 72, 52, 0xb8cee3, "bytes", cap - 11);
    if (h < 92)
        return;
    int binary = len > 0 && !Utf8TextPrefix(bytes, (unsigned)len, a->size > (unsigned)len);
    txt(f, s, x + 6, 68, 0x83a6c5,
        len < 0  ? "Read error"
        : !len   ? "Empty file"
        : binary ? "HEX / preview"
                 : "UTF-8 / preview",
        cap);
    const char *hex = "0123456789ABCDEF";
    int offset = !binary && len > 0 && Utf8HasBom(bytes, (unsigned)len) ? 3 : 0;
    for (int i = offset, y = 82; i < len && y + 8 <= h - 13; y += 11) {
        char line[121];
        int k = 0;
        while (i < len && k + (binary ? 3 : 1) <= cap && k < 118) {
            unsigned c = bytes[i];
            if (binary) {
                i++;
                line[k++] = hex[c >> 4];
                line[k++] = hex[c & 15];
                line[k++] = ' ';
            } else {
                int step = Utf8Decode(bytes + i, (unsigned)(len - i), &c);
                if (!step) {
                    i = len;
                    break;
                } // preview may end mid-scalar
                i += step;
                if (c == 13) {
                    if (i < len && bytes[i] == 10)
                        i++;
                    break;
                }
                if (c == 10)
                    break;
                line[k++] = (char)(c == 9 ? ' ' : c >= 32 && c <= 126 ? c : '?');
            }
        }
        line[k] = 0;
        txt(f, s, x + 6, y, 0xe0edfa, line, cap);
    }
}

void FilesPaint(Window *win, const Framebuffer *f)
{
    int s = win->scale, w = (int)f->width / s, h = (int)f->height / s;
    if (modal) {
        dialogPaint(f, w, h, s);
        return;
    }
    int page = rows(h), edge = split(w);
    Button b[6];
    int end = toolbar(b, w, s, page);
    for (int i = 0; i < 6; i++)
        ButtonPaint(f, s, b + i, &state);
    if (w - end >= 84)
        txt(f, s, w - 80, 6, 0x65ead1, "NVMe / FAT32", 12);
    static char path[8450];
    int k = 0;
    path[k++] = '/';
    for (int i = 1; i <= depth; i++) {
        for (int j = 0; stack[i].name[j]; j++)
            path[k++] = stack[i].name[j];
        path[k++] = '/';
    }
    path[k] = 0;
    int cap = (w - 10) / 6;
    fill(f, s, 0, 19, w, 13, 0x0e2033);
    txt(f, s, 5, 22, 0xcadff5, path + (k > cap ? k - cap : 0), cap);
    if (count <= 0) {
        txt(f, s, 5, 37, 0xffc374,
            count == -1 ? "No MyOS FAT32 volume"
            : count < 0 ? "Directory read error"
            : notice    ? notice
                        : "Empty folder",
            cap);
        return;
    }
    if (detail) {
        info(f, s, 0, w, h);
        if (notice)
            txt(f, s, 5, h - 10, 0xffba74, notice, cap);
        return;
    }
    if (!browseOnly) {
        if (indexNow < top)
            top = indexNow;
        if (indexNow >= top + page)
            top = indexNow - page + 1;
    }
    top = count <= page ? 0 : vClamp(top, count - page);
    VBar scroll = vMake(edge * s, (h >= 73 ? 44 : 32) * s, (h - 13) * s, s, count, page, top);
    int pane = edge;
    edge -= scroll.w / s;
    int y = h >= 73 ? 44 : 32;
    if (h >= 73) {
        txt(f, s, 19, 35, 0x86a8c5, "NAME", 4);
        if (edge >= 190)
            txt(f, s, edge - 76, 35, 0x86a8c5, "SIZE / BYTES", 12);
    }
    char num[12];
    for (int j = 0; j < page && top + j < count; j++, y += 16) {
        int i = top + j;
        FatItem *a = entries + i;
        if (i == indexNow) {
            fill(f, s, 0, y, edge, 15, 0x24536a);
            fill(f, s, 0, y, 2, 15, 0x65ead1);
        }
        if (a->folder) {
            fill(f, s, 6, y + 4, 5, 2, 0xffd393);
            fill(f, s, 6, y + 6, 10, 6, 0xffb563);
        } else {
            fill(f, s, 7, y + 3, 8, 10, 0x94bffd);
            fill(f, s, 9, y + 6, 4, 1, 0x304b67);
            fill(f, s, 9, y + 9, 4, 1, 0x304b67);
        }
        txt(f, s, 19, y + 4, 0xf0f6ff, a->name, (edge - (edge >= 190 ? 98 : 22)) / 6);
        if (edge >= 190)
            txt(f, s, edge - 76, y + 4, 0xb7d2ec,
                i == HERE     ? "Refresh"
                : i == PARENT ? (depth ? "Up" : "Root")
                : a->folder   ? "Folder"
                              : decimal(num + 11, a->size),
                10);
    }
    vDraw(f, scroll, &filesDrag);
    if (pane < w)
        info(f, s, pane, w - pane, h);
    if (h >= 61) {
        txt(f, s, 5, h - 10, 0x65ead1,
            indexNow < FIRST_ITEM ? "-" : decimal(num + 11, indexNow - FIRST_ITEM + 1), 4);
        txt(f, s, 31, h - 10, 0x86a8c5, "/", 1);
        txt(f, s, 41, h - 10, 0xcadff5, decimal(num + 11, count - FIRST_ITEM), 4);
        txt(f, s, 70, h - 10, 0xffc374,
            notice                ? notice
            : count == FIRST_ITEM ? "Empty"
            : more                ? "First 512"
            : clipMode            ? "Paste ready"
                                  : "F9 Menu",
            w >= 395 ? 20 : 9);
        if (w >= 395)
            txt(f, s, w - 202, h - 10, 0xb8cee3, "Enter Open   Backspace Up   F5", 32);
    }
}

int FilesEvent(Window *w, WmEvent e, int down)
{
    int s = w->scale, width = w->box.w / s - 4, h = w->box.h / s - 21, page = rows(h);
    if (!modal && !detail &&
        vInput(vMake(split(width) * s, (h >= 73 ? 44 : 32) * s, (h - 13) * s, s, count, page, top),
               &filesDrag, e, &top)) {
        pressed = -1;
        browseOnly = 1;
        return 1;
    }
    if (e.type == WM_KEY)
        browseOnly = 0;
    if (e.type == WM_BLUR || e.type == WM_MIN) {
        ButtonState empty = {0};
        state = empty;
        pressed = -1;
        return 1;
    }
    if (modal)
        return dialogEvent(e, width, h, s, down);
    if (e.type == WM_KEY || e.type == WM_DOWN)
        notice = 0;
    if (e.type == WM_KEY && !state.pressed) {
        if (e.detail == 60 || e.detail == 83) {
            if (count > 0)
                FilesAction(e.detail == 60 ? FM_RENAME : FM_DELETE);
            return 1;
        }
        switch (e.detail) {
            case 28:
                perform(OPEN, page);
                break;
            case 14:
            case 75:
                perform(UP, page);
                break;
            case 77:
                if (!detail)
                    perform(OPEN, page);
                break;
            case 63:
                perform(REFRESH, page);
                break;
            case 71:
                perform(ROOT, page);
                break;
            case 72:
            case 80:
            case 73:
            case 81:
                perform(e.detail == 72 || e.detail == 73 ? PREV : NEXT,
                        e.detail == 72 || e.detail == 80 ? 1 : page);
                break;
            default:
                return 0;
        }
        return 1;
    }
    if (e.type != WM_DOWN && e.type != WM_UP && e.type != WM_MOTION)
        return 0;
    Button b[6];
    toolbar(b, width, s, page);
    int old = state.hot, id = ButtonPointer(&state, b, 6, e.x, e.y, down);
    int y = e.y - (h >= 73 ? 44 : 32) * s, row = y / (16 * s);
    int i =
        !detail && e.x >= 0 && e.x < split(width) * s && y >= 0 && row < page && top + row < count
            ? top + row
            : -1;
    if (e.type == WM_DOWN)
        pressed = i;
    if (e.type == WM_UP) {
        if (id)
            perform(id, page);
        else if (i >= 0 && i == pressed) {
            if (i == indexNow)
                perform(OPEN, page);
            else {
                browseOnly = 0;
                indexNow = i;
                preview();
            }
        }
        pressed = -1;
    }
    return old != state.hot || e.type != WM_MOTION;
}

int FilesModal(void)
{
    return modal != 0;
}

int FilesMenu(Menu *p, Window *w, int x, int y, int keyboard)
{
    static const char *names[] = {"New folder", "Copy",   "Cut",       "Paste",
                                  "Rename",     "Delete", "Properties"};
    int s = w->scale, h = w->box.h / s - 21;
    int hit = count > 0;
    if (!keyboard && !detail) {
        int dx = x - w->box.x - 2 * s, dy = y - w->box.y - (18 + (h >= 73 ? 44 : 32)) * s;
        if (dx < split(w->box.w / s - 4) * s) {
            int j = dy / (16 * s);
            hit = dx >= 0 && dy >= 0 && j < rows(h) && top + j < count;
            if (hit) {
                indexNow = top + j;
                preview();
            }
        }
    }
    hit = hit && indexNow >= FIRST_ITEM;
    int file = hit && !entries[indexNow].folder;
    int on[] = {count >= 0, file, file, clipMode && count >= 0, hit, hit, hit};
    for (int i = 0; i < 7; i++) {
        MenuItem it = {names[i], FM_NEW + i, on[i], 0};
        p->items[i] = it;
    }
    return 7;
}

static void selectName(const char *name)
{
    for (int i = FIRST_ITEM; i < count; i++) {
        int j = 0;
        while (name[j] && name[j] == entries[i].name[j])
            j++;
        if (!name[j] && !entries[i].name[j]) {
            indexNow = i;
            preview();
            return;
        }
    }
}

void FilesAction(int id)
{
    if (count < 0 || (indexNow < FIRST_ITEM && id != FM_NEW && id != FM_PASTE))
        return;
    if (id == FM_PASTE && !clipMode)
        return;
    unsigned dir = stack[depth].dir;
    notice = 0;
    pressed = -1;
    state = (ButtonState){0};
    if (id == FM_COPY || id == FM_CUT) {
        clip = entries[indexNow];
        clipDir = dir;
        clipMode = id;
        notice = id == FM_CUT ? "Cut - paste to move" : "Copied";
        return;
    }
    if (id == FM_PASTE && clipMode) {
        notice = FatManage(clipMode, clipDir, &clip, dir, 0);
        reload();
        if (!notice) {
            selectName(clip.name);
            notice = clipMode == FM_CUT ? "Moved" : "Pasted";
            if (clipMode == FM_CUT)
                clipMode = 0;
        }
        return;
    }
    modal = id;
    used = 0;
    input[0] = 0;
    if (id == FM_RENAME || id == FM_DELETE || id == FM_INFO) {
        while (entries[indexNow].name[used]) {
            input[used] = entries[indexNow].name[used];
            used++;
        }
        input[used] = 0;
    }
    replaceName = id == FM_RENAME;
    caret = replaceName ? used : 0;
}

static void finish(int accept)
{
    int id = modal;
    state = (ButtonState){0};
    modal = 0;
    notice = 0;
    if (!accept || id == FM_INFO)
        return;
    unsigned dir = stack[depth].dir;
    FatItem *a = id == FM_NEW ? 0 : entries + indexNow;
    notice = FatManage(id, dir, a, 0, input);
    if (notice && (id == FM_NEW || id == FM_RENAME)) {
        modal = id;
        replaceName = 0;
        return;
    }
    if (!notice && a && clipMode && dir == clipDir && a->cluster == clip.cluster)
        clipMode = 0;
    reload();
    if (!notice) {
        if (id != FM_DELETE)
            selectName(input);
        notice = id == FM_DELETE ? "Deleted" : id == FM_NEW ? "Folder created" : "Renamed";
    }
}

typedef struct {
    int x, y, width, cols, rows, first;
} NameBox;

static NameBox nameBox(int w, int h)
{
    NameBox d;
    d.x = w > 392 ? (w - 392) / 2 : 0;
    d.width = w - 2 * d.x;
    d.cols = (d.width - 16) / 6;
    if (d.cols < 1)
        d.cols = 1;
    int lines = 255 / d.cols + 1;
    int height = 60 + lines * 11;
    if (height < 92)
        height = 92;
    d.y = h > height ? (h - height) / 2 : 0;
    d.rows = (h - 2 * d.y - 60) / 11;
    if (d.rows < 1)
        d.rows = 1;
    d.first = caret / d.cols - d.rows + 1;
    if (d.first < 0)
        d.first = 0;
    return d;
}

static int dialogButtons(Button *b, int w, int h, int s)
{
    NameBox d = nameBox(w, h);
    int x = d.x, bottom = h - d.y - 18;
    Button ok = {{(x + 5) * s, bottom * s, 55 * s, 15 * s},
                 modal == FM_DELETE ? "Delete"
                 : modal == FM_INFO ? "Close"
                                    : "OK",
                 1,
                 1,
                 0};
    Button cancel = {{(x + 63) * s, bottom * s, 55 * s, 15 * s}, "Cancel", 2, 1, 0};
    b[0] = ok;
    b[1] = cancel;
    return modal == FM_INFO ? 1 : 2;
}

static void dialogPaint(const Framebuffer *f, int w, int h, int s)
{
    NameBox d = nameBox(w, h);
    int x = d.x, y = d.y, width = d.width, cap = (width - 10) / 6;
    unsigned accent = modal == FM_DELETE ? 0xffac84 : 0x65ead1;
    fill(f, s, 0, 0, w, h, 0x102237);
    fill(f, s, x, y, width, h - 2 * y, 0x1c344d);
    fill(f, s, x, y, width, 2, accent);
    txt(f, s, x + 5, y + 5, accent,
        modal == FM_NEW      ? "New folder"
        : modal == FM_RENAME ? "Rename"
        : modal == FM_DELETE ? "Delete permanently?"
                             : "Properties",
        cap);
    FatItem *a = entries + indexNow;
    int edit = modal == FM_NEW || modal == FM_RENAME;
    fill(f, s, x + 4, y + 16, width - 8, 11 * d.rows + 4, 0x102237);
    for (int row = 0; row < d.rows; row++) {
        int offset = (row + d.first) * d.cols;
        if (offset > used)
            break;
        int n = used - offset;
        if (n > d.cols)
            n = d.cols;
        if (replaceName && n)
            fill(f, s, x + 7, y + 18 + 11 * row, n * 6, 10, 0x285b75);
        txt(f, s, x + 7, y + 19 + 11 * row, 0xffffff, input + offset, d.cols);
    }
    if (edit)
        fill(f, s, x + 7 + 6 * (caret % d.cols), y + 18 + 11 * (caret / d.cols - d.first), 1, 10,
             accent);
    if (h >= 65) {
        int line = h - y - 31;
        char num[12];
        if (modal == FM_INFO) {
            txt(f, s, x + 5, line, 0xbcd6ee, a->folder ? "Folder" : "Bytes", 7);
            if (!a->folder)
                txt(f, s, x + 53, line, 0xffffff, decimal(num + 11, a->size), 10);
            if (width >= 245) {
                txt(f, s, x + 120, line, 0xbcd6ee, "Cluster", 7);
                txt(f, s, x + 173, line, 0xffffff, decimal(num + 11, a->cluster), 10);
            }
        } else
            txt(f, s, x + 5, line, notice ? 0xffba74 : 0xbcd6ee,
                notice ? notice
                : edit ? "Left / Right   Home / End   Ctrl+A"
                       : "No recycle bin",
                cap);
        if (used >= d.cols * d.rows)
            txt(f, s, x + width - 65, y + 5, accent, "Up / Down", 10);
    }
    Button b[2];
    int n = dialogButtons(b, w, h, s);
    for (int i = 0; i < n; i++)
        ButtonPaint(f, s, b + i, &state);
}

static int dialogEvent(WmEvent e, int w, int h, int s, int down)
{
    NameBox d = nameBox(w, h);
    int edit = modal == FM_NEW || modal == FM_RENAME;
    if (e.type == WM_KEY) {
        int k = e.detail & 255;
        if (k == 1) {
            finish(0);
            return 1;
        }
        if (k == 28) {
            finish(1);
            return 1;
        }
        notice = 0;
        if (k == 71)
            caret = 0;
        else if (k == 79)
            caret = used;
        else if (k == 75 || k == 72)
            caret -= k == 75 ? 1 : d.cols;
        else if (k == 77 || k == 80)
            caret += k == 77 ? 1 : d.cols;
        else if (!edit)
            return 0;
        else if ((e.detail & 512) && k == 30) {
            replaceName = 1;
            caret = used;
            return 1;
        } else if (k == 14 || k == 83) {
            if (replaceName)
                input[used = caret = 0] = 0;
            else if (k != 14 || caret) {
                if (k == 14)
                    caret--;
                if (caret < used) {
                    for (int i = caret; i < used; i++)
                        input[i] = input[i + 1];
                    used--;
                }
            }
        } else {
            char c = DesktopChar(e.detail);
            if (!c || (e.detail & 512))
                return 0;
            for (const char *bad = "\"*/:<>?\\|"; *bad; bad++)
                if (c == *bad) {
                    notice = "Invalid character";
                    return 1;
                }
            if (replaceName)
                input[used = caret = 0] = 0;
            if (used >= 255) {
                notice = "255 character limit";
                return 1;
            }
            for (int i = used; i >= caret; i--)
                input[i + 1] = input[i];
            input[caret++] = c;
            used++;
        }
        if (caret < 0)
            caret = 0;
        if (caret > used)
            caret = used;
        replaceName = 0;
        return 1;
    }
    if (e.type == WM_DOWN && edit) {
        int dx = e.x / s - d.x - 7, dy = e.y / s - d.y - 18;
        if (dx >= -3 && dx <= d.width - 12 && dy >= 0 && dy < 11 * d.rows) {
            int col = (dx + 3) / 6;
            if (col > d.cols)
                col = d.cols;
            caret = (dy / 11 + d.first) * d.cols + col;
            if (caret > used)
                caret = used;
            replaceName = 0;
            notice = 0;
            return 1;
        }
    }
    if (e.type != WM_DOWN && e.type != WM_MOTION && e.type != WM_UP)
        return 0;
    Button b[2];
    int n = dialogButtons(b, w, h, s), old = state.hot;
    int id = ButtonPointer(&state, b, n, e.x, e.y, down);
    if (id)
        finish(id == 1);
    return old != state.hot || e.type != WM_MOTION;
}

const char *FilesTakeText(void)
{
    if (!requested)
        return 0;
    requested = 0;
    return request;
}

void FilesRefresh(void)
{
    if (!modal)
        reload();
}

// Reuse the normal folder navigation so Up returns to the right parent.
void FilesCurrentDirectory(void)
{
    char path[1024], part[256];
    if (modal || !FatPrompt(path))
        return;
    perform(ROOT, 1);
    int i = 1;
    while (path[i]) {
        int n = 0;
        while (path[i] && path[i] != '/') {
            if (n == 255)
                return;
            part[n++] = path[i++];
        }
        part[n] = 0;
        if (path[i])
            i++;
        if (count <= 0)
            return;
        selectName(part);
        FatItem *a = entries + indexNow;
        int j = 0;
        while (part[j] && part[j] == a->name[j])
            j++;
        if (part[j] || a->name[j] || !a->folder) {
            notice = "Path unavailable";
            return;
        }
        perform(OPEN, 1);
    }
}
