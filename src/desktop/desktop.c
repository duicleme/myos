#include "desktop.h"
#include "editor_host.h"
#include "terminal.h"
#include "sound.h"
#include "player.h"
#include "gpu.h"
#include "smp.h"
#include "ftp_ui.h"
#include "editor.h"
#include "explorer.h"
#include "compositor.h"
#include "cursor.h"
#include "graphics.h"
#include "font.h"
#include "mouse.h"
#include "physical_memory.h"
#include "ui.h"

static Wm desktop;
static Cursor pointer;
static char text[35];
static int length, theme;

static void label(const Framebuffer *f, int x, int y, int z, unsigned rgb, const char *msg)
{
    FontStyle st = {(unsigned)z, GfxRGB(f, rgb), 0, 0};
    FontText(f, x, y, msg, 64, st);
}

static void digits(char *end, unsigned n)
{
    for (int i = 0; i < 4; i++) {
        *end-- = (char)('0' + n % 10);
        n /= 10;
    }
}

static void systemView(Window *w, const Framebuffer *f)
{
    int s = w->scale;
    char mode[] = "0000 x 0000";
    digits(mode + 3, desktop.width);
    digits(mode + 10, desktop.height);
#ifdef MYOS_SMP
    label(f, 7 * s, 7 * s, s, 0x86a8c5, GpuBltActive() ? "DISPLAY / BLT" : "DISPLAY / GOP");
#else
    label(f, 7 * s, 7 * s, s, 0x86a8c5, "DISPLAY / GOP");
#endif
    label(f, 7 * s, 20 * s, f->width >= 150u * s ? 2 * s : s, 0xe6f3ff, mode);
    label(f, 7 * s, 42 * s, s, 0x65ead1, "x86_64 / UEFI");
    label(f, 7 * s, 56 * s, s, 0xb8cee3, "PS/2 Mouse + Keyboard");
    label(f, 7 * s, 70 * s, s, 0xb8cee3, "32-bit framebuffer");
#ifdef MYOS_SMP
    label(f, 7 * s, 84 * s, s, 0xb8cee3, GpuBltActive() ? "BLT + CPU" : "CPU / SSE2");
#else
    label(f, 7 * s, 84 * s, s, 0xb8cee3, "CPU compositor");
#endif
    if (f->height >= 110u * s) {
        unsigned mb = (unsigned)(FreePhysicalPageCount() / 256);
        char ram[] = "000000 MiB free";
        for (int i = 5; i >= 0; i--) {
            ram[i] = (char)('0' + mb % 10);
            mb /= 10;
        }
        label(f, 7 * s, 98 * s, s, 0xffba74, ram);
    }
}

enum {
    SYSTEM = 1,
    GRAPHICS,
    TEXT,
    FILES,
    EDITOR,
    TERMINAL,
    FTPAPP,
    COLOR,
    RINGS,
    RESET,
    CLEAR,
    STARS,
    MINIMIZE,
    MAXIMIZE,
    CLOSE,
    NEXT,
    EXIT
};

// The menu, painter list and window slots have the same order.
enum {
    APP_SYSTEM,
    APP_GRAPHICS,
    APP_TEXT,
    APP_FILES,
    APP_EDITOR,
    APP_TERMINAL,
    APP_FTP,
    APP_PLAYER,
    APP_COUNT
};

static const char *titles[APP_COUNT] = {"System", "Graphics", "Text", "Files",
                                        "Editor", "Terminal", "FTP",  "MP4 Player"};
static const char *tabs[] = {"Apps", "View", "Window"};
static ButtonState states[APP_COUNT];
static Window *apps[APP_COUNT];
static Rect layout[APP_COUNT];
static Menu popup;
static int capsOn, openTab, hoverTab, stars, rings, swallow, quit, failed;

static int controls(int i, int width, int height, int s, Button *list)
{
    int y = height - 20 * s;
    if (i == 1) {
        int unit = (width - 8 * s) / 3;
        Button a = {{2 * s, y, unit, 17 * s}, "Color", COLOR, 1, 0};
        Button b = {{4 * s + unit, y, unit, 17 * s}, "Orbit", RINGS, 1, rings};
        Button c = {
            {6 * s + 2 * unit, y, unit, 17 * s}, "Reset", RESET, theme || !rings || !stars, 0};
        list[0] = a;
        list[1] = b;
        list[2] = c;
        return 3;
    }
    if (i == 2) {
        Button a = {{width - 46 * s, y, 43 * s, 17 * s}, "Clear", CLEAR, length > 0, 0};
        list[0] = a;
        return 1;
    }
    return 0;
}

static void buttons(const Framebuffer *f, int i, int s)
{
    Button items[3];
    int n = controls(i, f->width, f->height, s, items);
    for (int j = 0; j < n; j++)
        ButtonPaint(f, s, items + j, states + i);
}

static void graphicsView(Window *w, const Framebuffer *f)
{
    int s = w->scale, a = (int)f->width, b = (int)f->height - 23 * s;
    int x = a / 2, y = b / 2, r = (b < a ? b : a) * 2 / 5;
    unsigned blue = GfxRGB(f, 0x819eff), mint = GfxRGB(f, 0x65ead1), gold = GfxRGB(f, 0xffb36b);
    unsigned color = theme == 0 ? gold : theme == 1 ? mint : blue;
    if (stars)
        for (int i = 0; i < 100; i++)
            GfxPixel(f, (i * 191 + 27) % a, (i * 73 + 5) % b, GfxRGB(f, 0x7192b2));
#ifdef MYOS_SMP
    if (GpuCube(f, b)) {
        buttons(f, 1, s);
        return;
    }
#endif
    if (rings) {
        GfxCircle(f, x, y, r, blue, 0);
        GfxCircle(f, x, y, r * 3 / 4, mint, 0);
        GfxCircle(f, x + r * 3 / 5, y - r * 4 / 5, 3 * s, mint, 1);
        GfxCircle(f, x - r * 3 / 4, y, 4 * s, blue, 1);
    }
    GfxCircle(f, x, y, r / 2, color, 1);
    buttons(f, 1, s);
}

static void typeView(Window *w, const Framebuffer *f)
{
    int s = w->scale, h = (int)f->height;
    label(f, 6 * s, 5 * s, s, 0x86a8c5, "TYPE / BACKSPACE");
    int cap = ((int)f->width - 14 * s) / (6 * s), start = length > cap ? length - cap : 0;
    label(f, 6 * s, 20 * s, s, 0xffffff, text + start);
    GfxFill(f, 6 * s + 6 * s * (length - start), 20 * s, s, 8 * s, GfxRGB(f, 0x65ead1));
    if (h >= 63 * s)
        label(f, 6 * s, h - 16 * s, s, 0xffb36b, "Aa 0123");
    buttons(f, 2, s);
}

static void barDirty(Wm *m)
{
    Rect bar = {0, 0, m->width, m->ceiling};
    Invalidate(m, bar);
}

static Rect tabBox(int i, int s)
{
    Rect r = {(49 + i * 54) * s, 0, 54 * s, 19 * s};
    return r;
}

static void overlay(const Framebuffer *f)
{
    Wm *m = &desktop;
    int s = m->scale;
    GfxFill(f, 0, 0, m->width, m->ceiling, GfxRGB(f, 0x102237));
    label(f, 5 * s, 6 * s, s, 0x65ead1, "MyOS");
    for (int i = 0; i < 3; i++) {
        Rect r = tabBox(i, s);
        if (openTab == i || hoverTab == i)
            GfxFill(f, r.x, 0, r.w, r.h, GfxRGB(f, openTab == i ? 0x65ead1 : 0x2b4965));
        label(f, r.x + 8 * s, 6 * s, s, openTab == i ? 0x092333 : 0xe6f2ff, tabs[i]);
    }
    int space = m->width - 386 * s;
    int z = space >= 276 * s ? s : 1;
    if (space >= 198 * z) {
        int x = 216 * s, y = (m->ceiling - 7 * z) / 2;
        for (unsigned i = 0; i < SmpCount() && i < 4; i++) {
            char name[] = "C0 000%";
            unsigned p = SmpUsage(i);
            name[1] = (char)('0' + i);
            name[3] = p == 100 ? '1' : ' ';
            name[4] = p < 10 ? ' ' : (char)('0' + p / 10 % 10);
            name[5] = (char)('0' + p % 10);
            label(f, x, y, z, p >= 80 ? 0xffbb63 : 0x83dfcd, name);
            x += 49 * z;
        }
    }
    label(f, m->width - 163 * s, 6 * s, s, failed ? 0xffb36b : 0xa2b8cd,
          failed        ? "Not enough memory"
          : SoundBusy() ? "Audio ON  F9 Stop F10 Menu"
                        : "F10 Menu   Tab   Esc Shell");
    if (openTab >= 0)
        MenuPaint(f, &popup);
}

static void dismiss(Wm *m)
{
    if (openTab >= 0)
        Invalidate(m, popup.box);
    openTab = -1;
    hoverTab = -1;
    barDirty(m);
}

static void item(int i, const char *name, int action, int enabled, int checked)
{
    MenuItem a = {name, action, enabled, checked};
    popup.items[i] = a;
}

static void openMenu(Wm *m, int which, int x, int y, int keyboard)
{
    dismiss(m);
    openTab = which;
    Window *w = m->focus;
    int count = 4;
    if (which == 4) {
        count = FilesMenu(&popup, w, x, y, keyboard);
    } else if (which == 0 || which == 3) {
        for (int i = 0; i < APP_PLAYER; i++)
            item(i, titles[i], i + 1, 1, apps[i] && apps[i]->live && !apps[i]->mini);
        count = 8;
        item(7, "Exit to shell", EXIT, 1, 0);
    } else if (which == 1) {
        int ok = apps[APP_GRAPHICS] != 0;
        item(0, "Next color", COLOR, ok, 0);
        item(1, "Orbit lines", RINGS, ok, rings);
        item(2, "Stars", STARS, ok, stars);
        item(3, "Reset graphics", RESET, ok && (theme || !rings || !stars), 0);
    } else {
        item(0, "Next window", NEXT, w != 0, 0);
        item(1, "Minimize", MINIMIZE, w != 0, 0);
        item(2, w && w->maxi ? "Restore" : "Maximize", MAXIMIZE, w != 0, 0);
        item(3, "Close", CLOSE, w != 0, 0);
    }
    if (which < 3) {
        x = tabBox(which, m->scale).x;
        y = m->ceiling;
    }
    MenuOpen(&popup, x, y, m->width, m->desk, m->scale, count);
    if (keyboard)
        MenuStep(&popup, 1);
    Invalidate(m, popup.box);
}

static int openFilesPath(char path[1024])
{
    return apps[APP_FILES] && FilesPath(path);
}

static void launch(Wm *m, int i)
{
    static const Painter paint[APP_COUNT] = {systemView,  graphicsView,  typeView,   FilesPaint,
                                             EditorPaint, TerminalPaint, FtpUiPaint, VideoPaint};
    if (apps[i])
        WmFocus(m, apps[i]);
    else {
        ButtonState empty = {0};
        states[i] = empty;
        if (i == APP_TEXT) {
            length = 0;
            text[0] = 0;
        }
        if (i == APP_FILES)
            FilesStart();
        if (i == APP_TERMINAL)
            TerminalStart();
        if (i == APP_FTP)
            FtpUiStart(openFilesPath);
        if (i == APP_EDITOR) {
            EditorStart();
            ed.caps = capsOn;
        }
        apps[i] = WmCreate(m, i == APP_EDITOR && IsEditorElf() ? "Editor.ELF / Ring 3" : titles[i],
                           layout[i], paint[i], 0);
        if (i == APP_EDITOR && !apps[i])
            EndEditorElf();
        if (i == APP_EDITOR)
            m->guard = apps[i];
    }
    failed = apps[i] == 0;
    barDirty(m);
}

static void editorResult(Wm *m)
{
    int result = ed.result;
    ed.result = 0;
    if (EditorDiskChanged() && apps[APP_FILES]) {
        FilesRefresh();
        WmRedraw(m, apps[APP_FILES]);
    }
    if (result == ED_CLOSE) {
        m->guard = 0;
        WmClose(m, apps[APP_EDITOR]);
        return;
    }
    if (result == ED_QUIT) {
        quit = 1;
        return;
    }
    if (result == ED_OPEN)
        launch(m, APP_FILES);
    WmRedraw(m, apps[APP_EDITOR]);
}

static void leave(Wm *m)
{
    if (apps[APP_EDITOR] && ed.dirty) {
        WmFocus(m, apps[APP_EDITOR]);
        EditorAction(ED_QUIT);
        editorResult(m);
    } else
        quit = 1;
}

static void action(Wm *m, int id)
{
    if (id >= 100 && apps[APP_FILES]) {
        FilesAction(id);
        WmRedraw(m, apps[APP_FILES]);
        return;
    }
    if (id >= SYSTEM && id <= FTPAPP) {
        launch(m, id - 1);
        return;
    }
    switch (id) {
        case COLOR:
            theme = (theme + 1) % 3;
            break;
        case STARS:
            stars = !stars;
            break;
        case RINGS:
            rings = !rings;
            break;
        case RESET:
            theme = 0;
            rings = stars = 1;
            break;
        case CLEAR:
            length = 0;
            text[0] = 0;
            WmRedraw(m, apps[APP_TEXT]);
            return;
        case MINIMIZE:
            WmMinimize(m, m->focus);
            return;
        case MAXIMIZE:
            WmToggleMax(m, m->focus);
            return;
        case CLOSE:
            if (m->focus && m->focus == apps[APP_EDITOR]) {
                EditorAction(ED_CLOSE);
                editorResult(m);
            } else
                WmClose(m, m->focus);
            return;
        case NEXT:
            WmKey(m, 15);
            return;
        case EXIT:
            leave(m);
            return;
        default:
            return;
    }
    WmRedraw(m, apps[APP_GRAPHICS]);
}

static void events(Wm *m)
{
    static const char keys[] = "??1234567890-???QWERTYUIOP????ASDFGHJKL?????ZXCVBNM?.???? ";
    WmEvent e;
    while (WmPoll(m, &e)) {
        int i = 0;
        while (i < APP_COUNT && (!apps[i] || apps[i]->id != e.id))
            i++;
        if (i == APP_COUNT)
            continue;
        Window *w = apps[i];
        ButtonState *st = states + i;
        if (e.type == WM_CLOSE) {
            if (i == APP_EDITOR)
                EndEditorElf();
            if (i == APP_TERMINAL)
                TerminalCancelSecret();
            if (i == APP_FTP)
                FtpUiClose();
            if (i == APP_PLAYER)
                VideoClose();
            apps[i] = 0;
            continue;
        }
        if (i == APP_PLAYER) {
            if (e.type == WM_KEY || e.type == WM_DOWN) {
                VideoEvent(w, e);
                WmRedraw(m, w);
            }
            continue;
        }
        if (i == APP_FTP) {
            if (FtpUiEvent(w, e))
                WmRedraw(m, w);
            if (FtpUiDiskChanged() && apps[APP_FILES]) {
                FilesRefresh();
                WmRedraw(m, apps[APP_FILES]);
            }
            continue;
        }
        if (i == APP_TERMINAL) {
            int part = TerminalDamage(e, m->buttons & 1);
            int r = TerminalEvent(w, e, m->buttons & 1);
            if (r == TERM_UNCHANGED)
                continue;
            if (!r && part) {
                int s = w->scale;
                Rect strip = {w->box.x + 2 * s, w->box.y + (part == 1 ? w->box.h - 20 * s : 18 * s),
                              w->box.w - 4 * s, 18 * s};
                WindowDraw(w);
                Invalidate(m, strip);
                continue;
            }
            if (r == TERM_EXIT) {
                WmClose(m, w);
                continue;
            }
            WmRedraw(m, w);
            if (r == TERM_DESKTOP) {
                for (int j = APP_FILES; j <= APP_EDITOR; j++) {
                    if (!apps[j]) {
                        launch(m, j);
                        if (failed)
                            break;
                    } else if (apps[j]->mini)
                        WmFocus(m, apps[j]);
                }
                WmFocus(m, w);
                continue;
            }
            if (r == TERM_FTP)
                launch(m, APP_FTP);
            if (r == TERM_FILES) {
                launch(m, APP_FILES);
                if (apps[APP_FILES]) {
                    FilesCurrentDirectory();
                    WmRedraw(m, apps[APP_FILES]);
                }
            }
            if (r == TERM_ELF) {
                if (TerminalLaunchElf(apps[APP_EDITOR] != 0))
                    launch(m, APP_EDITOR);
                WmRedraw(m, w);
            }
            if (r == TERM_EDITOR) {
                launch(m, APP_EDITOR);
                if (apps[APP_EDITOR] && TerminalPath()[0]) {
                    EditorLoad(TerminalPath());
                    editorResult(m);
                }
            }
            if ((r == TERM_REFRESH || r == TERM_RESET) && apps[APP_FILES]) {
                if (r == TERM_RESET || FilesModal())
                    FilesStart();
                else
                    FilesRefresh();
                WmRedraw(m, apps[APP_FILES]);
            }
            continue;
        }
        if (i == APP_EDITOR) {
            if (e.type == WM_REQUEST)
                EditorAction(ED_CLOSE);
            else if (e.type == WM_MOTION && !ed.drag && !ed.tab && !ed.modal)
                continue;
            else
                EditorEvent(w, e, m->buttons & 1);
            editorResult(m);
            continue;
        }
        if (i == APP_FILES) {
            if (FilesEvent(w, e, m->buttons & 1))
                WmRedraw(m, w);
            const char *path = FilesTakeText();
            if (path) {
                launch(m, APP_EDITOR);
                if (apps[APP_EDITOR]) {
                    EditorLoad(path);
                    editorResult(m);
                }
            }
            continue;
        }
        if (e.type == WM_BLUR || e.type == WM_MIN) {
            st->pressed = st->hot = st->focus = 0;
            WmRedraw(m, w);
            continue;
        }
        if (i == APP_SYSTEM)
            continue;
        Button list[3];
        int s = m->scale, h = w->box.h - 21 * s;
        int n = controls(i, w->box.w - 4 * s, h, s, list);
        if (e.type == WM_KEY) {
            if (st->pressed)
                continue;
            if (i == APP_TEXT && e.detail != 75 && e.detail != 77 && e.detail != 28 &&
                e.detail != 57)
                st->focus = 0;
            if (i == APP_TEXT && !st->focus) {
                if (e.detail == 14 && length)
                    text[--length] = 0;
                else if ((unsigned)e.detail < sizeof(keys) - 1 && keys[e.detail] != '?' &&
                         length < 33) {
                    text[length++] = keys[e.detail];
                    text[length] = 0;
                }
            }
            int a = ButtonKey(st, list, n, e.detail);
            if (a) {
                action(m, a);
                st->focus = 0;
            }
            WmRedraw(m, w);
        }
        if (e.type == WM_MOTION || e.type == WM_DOWN || e.type == WM_UP) {
            int old = st->hot, pressed = st->pressed;
            int a = ButtonPointer(st, list, n, e.x, e.y, m->buttons & 1);
            if (i == APP_GRAPHICS && e.type == WM_DOWN && e.y >= 0 && e.y < h - 23 * s)
                action(m, COLOR);
            if (a)
                action(m, a);
            if (old != st->hot || pressed != st->pressed)
                WmRedraw(m, w);
        }
    }
}

static void point(Wm *m, int x, int y, int b)
{
    int prev = m->buttons, press = b & ~prev, tab = -1, s = m->scale;
    if (x < 0)
        x = 0;
    if (y < 0)
        y = 0;
    if (x >= m->width)
        x = m->width - 1;
    if (y >= m->height)
        y = m->height - 1;
    if (m->grab) {
        WmPointer(m, x, y, b);
        return;
    }
    m->x = x;
    m->y = y;
    for (int i = 0; i < 3; i++)
        if (Inside(tabBox(i, s), x, y))
            tab = i;
    for (int i = 1; i < 3; i++)
        if (states[i].hot) {
            Window *w = apps[i];
            if (!w || !Inside(w->box, x, y) || y < w->box.y + 18 * s || openTab >= 0) {
                states[i].hot = 0;
                WmRedraw(m, w);
            }
        }
    if (swallow) {
        if (!b)
            swallow = 0;
        return;
    }
    if (hoverTab != tab) {
        hoverTab = tab;
        barDirty(m);
    }
    if (press & 2) {
        int which = 3;
        for (int j = m->count - 1; j >= 0; j--) {
            Window *w = m->order[j];
            if (w->mini || !Inside(w->box, x, y))
                continue;
            if (w == apps[APP_FILES] && y >= w->box.y + 18 * s) {
                WmFocus(m, w);
                if (FilesModal()) {
                    swallow = 1;
                    return;
                }
                which = 4;
            }
            break;
        }
        openMenu(m, which, x, y, 0);
        if (which == 4)
            WmRedraw(m, apps[APP_FILES]);
        swallow = 1;
        return;
    }
    if (tab >= 0 && (press & 1)) {
        if (tab == openTab)
            dismiss(m);
        else
            openMenu(m, tab, x, y, 0);
        swallow = 1;
        return;
    }
    if (openTab >= 0) {
        if (openTab != 4 && tab >= 0 && tab != openTab && !b && popup.pressed == -1) {
            openMenu(m, tab, x, y, 0);
            return;
        }
        if (!Inside(popup.box, x, y) && (press & 1) && popup.pressed == -1) {
            dismiss(m);
            swallow = 1;
            return;
        }
        int old = popup.hot, p = popup.pressed;
        int a = MenuPointer(&popup, x, y, b & 1);
        if (old != popup.hot || p != popup.pressed)
            Invalidate(m, popup.box);
        if (a) {
            dismiss(m);
            action(m, a);
        }
        return;
    }
    WmPointer(m, x, y, b);
}

static void keypress(Wm *m, int key)
{
    int raw = key;
    key &= 255;
    if (key == 67 && SoundBusy()) {
        SoundDesktop(0);
        SoundDesktop(1);
        barDirty(m);
        return;
    }
    if (key == 58) {
        capsOn = (raw & 1024) != 0;
        if (apps[APP_EDITOR]) {
            ed.caps = capsOn;
            WmRedraw(m, apps[APP_EDITOR]);
        }
        return;
    }
    if (key == 1 && capsOn)
        raw |= 1024;
    if (openTab < 0 && apps[APP_FTP] && m->focus == apps[APP_FTP] && !m->grab &&
        (key != 68 && (key != 1 || FtpUiModal()))) {
        // Tab in modal must reach FTP rather than switching desktop windows.
        if (key == 15 && FtpUiModal()) {
            WmEvent e = {WM_KEY, apps[APP_FTP]->id, 0, 0, raw};
            FtpUiEvent(apps[APP_FTP], e);
            WmRedraw(m, apps[APP_FTP]);
        } else
            WmKey(m, raw);
        return;
    }
    if (openTab < 0 && apps[APP_TERMINAL] && m->focus == apps[APP_TERMINAL] && !m->grab &&
        (key != 1 || TerminalSecret()) && key != 68) {
        WmKey(m, raw);
        return;
    }
    if (openTab < 0 && apps[APP_EDITOR] && m->focus == apps[APP_EDITOR] &&
        (!m->grab || (ed.modal && m->grab == apps[APP_EDITOR])) &&
        (ed.modal || ed.tab || (key != 68 && key != 1))) {
        WmKey(m, raw);
        return;
    }
    if (key == 1 && openTab >= 0) {
        dismiss(m);
        return;
    }
    if (openTab < 0 && apps[APP_FILES] && m->focus == apps[APP_FILES]) {
        if (FilesModal()) {
            if (!m->grab)
                WmKey(m, raw);
            return;
        }
        if (key == 67 && !m->grab) {
            openMenu(m, 4, m->focus->box.x + 10, m->focus->box.y + 24 * m->scale, 1);
            return;
        }
    }
    if (key == 1) {
        leave(m);
        return;
    }
    if (m->grab)
        return;
    if (key == 68) {
        if (openTab >= 0)
            dismiss(m);
        else
            openMenu(m, 0, 0, 0, 1);
        return;
    }
    if (openTab < 0) {
        WmKey(m, key);
        return;
    }
    if (key == 75 || key == 77) {
        openMenu(m, (openTab % 3 + (key == 75 ? 2 : 1)) % 3, 0, 0, 1);
        return;
    }
    if (key == 72 || key == 80) {
        MenuStep(&popup, key == 72 ? -1 : 1);
        Invalidate(m, popup.box);
    }
    if (key == 28 || key == 57) {
        int a = MenuSelect(&popup);
        if (a) {
            dismiss(m);
            action(m, a);
        }
    }
}

int RunDesktop(const Framebuffer *f, DesktopMode mode)
{
    Wm *m = &desktop;
    if (!WmInit(m, f))
        return 0;
    int w = m->width, h = m->height;
    Rect a = {w / 20, h / 10, w * 41 / 100, h * 42 / 100};
    Rect b = {w / 2, h / 10, w * 45 / 100, h * 72 / 100};
    Rect c = {w / 20, h * 55 / 100, w * 41 / 100, h * 35 / 100};
    Rect d = {w / 8, h / 7, w * 3 / 4, h * 7 / 10};
    layout[APP_FILES] = d;
    Rect editorBox = {w / 6, h / 6, w * 7 / 10, h * 7 / 10};
    layout[APP_EDITOR] = editorBox;
    Rect terminalBox = {w / 8, h / 8, w * 3 / 4, h * 3 / 4};
    layout[APP_TERMINAL] = terminalBox;
    layout[APP_PLAYER] = (Rect){w / 24, h / 24, w * 11 / 12, h * 11 / 12};
    layout[APP_FTP] = (Rect){w / 12, h / 12, w * 5 / 6, h * 5 / 6};
    layout[APP_SYSTEM] = a;
    layout[APP_GRAPHICS] = b;
    layout[APP_TEXT] = c;
    m->ceiling = 19 * m->scale;
    m->overlay = overlay;
    theme = swallow = quit = failed = 0;
    stars = rings = 1;
    openTab = hoverTab = -1;
    for (int i = 0; i < APP_COUNT; i++)
        apps[i] = 0;
    if (mode != DESKTOP_X)
        for (int i = APP_SYSTEM; i <= APP_TEXT; i++) {
            launch(m, i);
            if (failed) {
                WmShutdown(m);
                return 0;
            }
        }
    if (mode == DESKTOP_X) {
        // X opens only Files, Editor and Terminal. Other apps start from the menu.
        int gap = 5 * m->scale, y = m->ceiling + gap, space = m->desk - y - gap;
        int left = (w - 3 * gap) * 42 / 100, right = w - left - 3 * gap,
            upper = (space - gap) * 56 / 100;
        layout[APP_FILES] = (Rect){gap, y, left, space};
        layout[APP_EDITOR] = (Rect){left + 2 * gap, y, right, upper};
        layout[APP_TERMINAL] = (Rect){left + 2 * gap, y + upper + gap, right, space - upper - gap};
        for (int i = APP_FILES; i <= APP_TERMINAL; i++) {
            launch(m, i);
            if (failed) {
                WmShutdown(m);
                EndEditorElf();
                return 0;
            }
        }
    } else if (mode == DESKTOP_FILES)
        launch(m, APP_FILES);
    else if (mode == DESKTOP_EDITOR)
        launch(m, APP_EDITOR);
    else if (mode == DESKTOP_TERMINAL)
        launch(m, APP_TERMINAL);
    else if (mode == DESKTOP_FTP)
        launch(m, APP_FTP);
    if (!PointerStart()) {
        PointerStop();
        WmShutdown(m);
        return 0;
    }
    pointer.fb = 0;
    pointer.scale = 0;
    SoundDesktop(1);
    while (!quit) {
#ifdef MYOS_SMP
        if (apps[APP_GRAPHICS] && GpuAnimate())
            WmRedraw(m, apps[APP_GRAPHICS]);
#endif
        if (VideoPending()) {
            VideoStart();
            launch(m, APP_PLAYER);
            if (apps[APP_PLAYER])
                WmRedraw(m, apps[APP_PLAYER]);
            else
                VideoClose();
        }
        Window *player = apps[APP_PLAYER];
        if (player && VideoTick() && player->live && !player->mini)
            Invalidate(m, WindowPaintClient(player));
        if (apps[APP_FTP] && FtpUiTick()) {
            WmRedraw(m, apps[APP_FTP]);
            if (FtpUiDiskChanged() && apps[APP_FILES]) {
                FilesRefresh();
                WmRedraw(m, apps[APP_FILES]);
            }
        }
        if (SmpSample())
            barDirty(m);
        events(m);
        PresentPointer(m, &pointer);

        MouseEvent e;
        int key = 0, result = PointerInput(&e, &key);

        if (result == 5) {
            if (apps[APP_GRAPHICS])
                WmRedraw(m, apps[APP_GRAPHICS]);
            continue;
        }
        if (result == 4)
            continue;
        if (result == 3) {
            barDirty(m);
            continue;
        }
        if (result == 1)
            point(m, m->x + e.dx, m->y + e.dy, e.left + 2 * e.right);
        else
            keypress(m, result == 2 ? key : 1);
    }
    VideoClose();
    SoundDesktop(0);
#ifdef MYOS_SMP
    GpuEndDesktop();
#endif
    PointerStop();
    if (apps[APP_FTP])
        FtpUiClose();
    TerminalCancelSecret();
    WmShutdown(m);
    EndEditorElf();
    return 1;
}
