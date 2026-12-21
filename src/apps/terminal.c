#include "myos_text.h"
#include "shell.h"
#include "tcpip.h"
#include "ftp.h"
#include "editor_host.h"
#include "desktop_char.h"
#include "sound.h"
#include "terminal.h"
#include "gpu.h"
#include "scrollbar.h"
#include "ui.h"
#include "graphics.h"
#include "font.h"
#include "fat32.h"

static VDrag termDrag;

#define LINES 256
#define LIMIT SHELL_LINE_LIMIT
#define HISTORY 32

enum { HELP = 10, CLEAR, OLDER, NEWER };

static unsigned long long serial;

typedef struct {
    unsigned long long id;
    char text[3100];
    unsigned ink;
    int length;
} Line;

static struct {
    Line lines[LINES];
    char history[HISTORY][LIMIT + 1], draft[LIMIT + 1], input[LIMIT + 1];
    char cwd[1024], file[1024];
    int start, count, n, pos, saved, historyNext, browse, scroll, maxScroll, secret;
    ButtonState buttons;
} t;

static const unsigned mint = 0x65ead1, white = 0xe0ecfa, dim = 0x93afca, gold = 0xffbd7c;

static int length(const char *s)
{
    int n = 0;
    while (s[n])
        n++;
    return n;
}

static char *append(char *p, const char *s)
{
    while (*s)
        *p++ = *s++;
    *p = 0;
    return p;
}

static void line(const char *s, unsigned ink)
{
    if (t.count == LINES) {
        t.start = (t.start + 1) % LINES;
        t.count--;
    }
    Line *r = &t.lines[(t.start + t.count++) % LINES];
    r->id = ++serial;
    int i = 0;
    while (i < 3099 && s[i]) {
        r->text[i] = s[i];
        i++;
    }
    r->text[i] = 0;
    r->length = i;
    r->ink = ink;
}

static void output(const char *s)
{
    unsigned ink = white;
    if (s[0] == 'F' && s[1] == 'A' && s[2] == 'I' && s[3] == 'L')
        ink = gold;
    else if (TextEqual(s, "OK") || TextEqual(s, "FILE SYSTEM IS HEALTHY"))
        ink = mint;
    else if (s[0] == 'D' && s[1] == ' ')
        ink = 0xffcd87;
    line(s, ink);
}

static void help(void)
{
    line("FILESYSTEM", mint);
    output("DIR  CD  PWD  TREE  TYPE  VOL  FREE  CHKDSK");
    output("MKDIR  RMDIR  COPY  MOVE  REN  DEL  TOUCH");
    output("WRITE  APPEND  OVERWRITE  BIG  SELFTEST");
    line("SYSTEM", mint);
    output("MP4 /HD352.MP4   VDECON VDECOFF VDECSTAT");
    output("GPUHELP GPUBENCH BLTPROF BLTON BLTOFF BLTSTAT");
    output("IPHELP IPTEST IPCONFIG IPSET PING UDP TCP");
    output("SOUNDINFO SOUNDOUT SOUNDPIN SOUNDTEST PLAY VOLUME");
    output("SOUNDDIAG SOUNDTRACE - audio diagnostics");
    output("DHCP LANTEST DNSSET NSLOOKUP TCPTEST NETSTAT");
    output("HTTPGET / HTTPSGET URL [OUTPUT FILE]");
    output("FTP / FTPHELP - graphical and shell FTP client");
    output("VER  MEM  SYSINFO  NETINFO  PS  THREADS");
    output("TASKLIST  TASKINFO  TASKTEST  TASKSTOP");
    line("DESKTOP", mint);
    output("X  FILES  EDITOR [file.txt]  ECHO  CLS  EXIT");
    output("EDINSTALL  RUN EDITOR.ELF");
    line("Up/Down history   PgUp/PgDn scroll   Ctrl+L clear", dim);
}

void TerminalStart(void)
{
    TerminalCancelSecret();
    termDrag.held = 0;
    t.start = t.count = t.n = t.pos = t.saved = t.historyNext = t.browse = t.scroll = t.maxScroll =
        0;
    t.buttons = (ButtonState){0};
    t.input[0] = 0;
    FatPrompt(t.cwd);
    line("MyOS Terminal   /   29-1", mint);
    line("HELP for commands   |   EXIT closes this window", dim);
    if (!t.cwd[0])
        line("No MyOS FAT32 volume. System commands available.", gold);
}

const char *TerminalPath(void)
{
    return t.file;
}

static int execute(void)
{
    if (t.secret) {
        if (FtpPasswordPending())
            FtpPassword(t.input, output);
        TerminalCancelSecret();
        return 0;
    }
    static char work[LIMIT + 1], echo[3100];
    char *p = append(echo, t.cwd[0] ? t.cwd : "MyOS");
    append(append(p, " > "), t.input);
    line(echo, mint);
    append(work, t.input);
    char *cmd = work;
    while (*cmd == ' ')
        cmd++;
    if (!*cmd)
        return 0;
    // Overwrite only the oldest slot; never shift the other 31 lines.
    append(t.history[t.historyNext], t.input);
    t.historyNext = (t.historyNext + 1) % HISTORY;
    if (t.saved < HISTORY)
        t.saved++;

    char *q = cmd;
    while (*q && *q != ' ') {
        if (*q >= 'a' && *q <= 'z')
            *q -= 32;
        q++;
    }
    int sep = *q != 0;
    if (sep)
        *q = 0;
    char *arg = q + sep;
    while (*arg == ' ')
        arg++;
    if (TextEqual(cmd, "HELP")) {
        help();
        return 0;
    }
    if (TextEqual(cmd, "CLS") || TextEqual(cmd, "CLEAR")) {
        t.count = t.start = 0;
        return 0;
    }
    if (TextEqual(cmd, "EXIT"))
        return TERM_EXIT;
    if (TextEqual(cmd, "ECHO")) {
        output(arg);
        return 0;
    }
    if (TextEqual(cmd, "X") && !*arg)
        return TERM_DESKTOP;
    if (TextEqual(cmd, "FTP") && !*arg)
        return TERM_FTP;
    if (TextEqual(cmd, "FILES") || TextEqual(cmd, "EXPLORER"))
        return TERM_FILES;
    if (TextEqual(cmd, "RUN"))
        for (char *a = arg; *a; a++)
            if (*a >= 'a' && *a <= 'z')
                *a -= 32;
    if (FatFtpBusy() && TextEqual(cmd, "EDINSTALL")) {
        output("FTP transfer active");
        return 0;
    }
    if (TextEqual(cmd, "EDINSTALL")) {
        InstallEditorElf(output);
        return TERM_REFRESH;
    }
    if (TextEqual(cmd, "RUN") && (TextEqual(arg, "EDITOR.ELF") || TextEqual(arg, "/EDITOR.ELF"))) {
        append(t.file, arg);
        return TERM_ELF;
    }
    if (TextEqual(cmd, "EDITOR")) {
        t.file[0] = 0;
        if (*arg) {
            if (*arg != '/' && (!t.cwd[0] || *t.cwd == '?')) {
                line("Use an absolute path on a mounted volume", gold);
                return 0;
            }
            char *dst = t.file;
            if (*arg != '/' && length(t.cwd) >= 1022) {
                line("Path too long", gold);
                return 0;
            }
            if (*arg != '/') {
                dst = append(dst, t.cwd);
                if (dst[-1] != '/')
                    dst = append(dst, "/");
            }
            if (*arg == 34 && length(arg) > 1 && arg[length(arg) - 1] == 34) {
                arg[length(arg) - 1] = 0;
                arg++;
                if (*arg == '/')
                    dst = t.file;
            }
            if (dst - t.file + length(arg) >= 1024) {
                line("Path too long", gold);
                return 0;
            }
            append(dst, arg);
        }
        return TERM_EDITOR;
    }
    int downloadCommand = TextEqual(cmd, "HTTPGET") || TextEqual(cmd, "HTTPSGET");
    if (sep)
        *q = ' ';
    if (FatFtpBusy()) {
        if (SoundCommand(cmd, output))
            return 0;
        if (sep)
            *q = 0;
        if (!TextEqual(cmd, "DIR") && !TextEqual(cmd, "PWD") && !TextEqual(cmd, "CD") &&
            !TextEqual(cmd, "TYPE") && !TextEqual(cmd, "VOL") && !TextEqual(cmd, "FREE") &&
            !TextEqual(cmd, "TREE")) {
            output("FTP transfer active - network and disk changes busy");
            return 0;
        }
        if (sep)
            *q = ' ';
    }
    int ftpResult = FtpCommand(cmd, output);
    if (ftpResult) {
        t.secret = ftpResult == 2;
        return t.secret ? 0 : TERM_REFRESH;
    }
    if (SoundCommand(cmd, output))
        return 0;
    if (IpCommand(cmd, output))
        return downloadCommand ? TERM_REFRESH : 0;
    if (sep)
        *q = 0;
    if (TerminalSystem(cmd, output))
        return 0;

    // The result tells Files how much of its view must be rebuilt.
    static const struct {
        const char *name;
        int result;
    } commands[] = {{"DIR", 0},
                    {"CD", 0},
                    {"PWD", 0},
                    {"TREE", 0},
                    {"TYPE", 0},
                    {"VOL", 0},
                    {"FREE", 0},
                    {"CHKDSK", 0},
                    {"MKDIR", TERM_REFRESH},
                    {"COPY", TERM_REFRESH},
                    {"MOVE", TERM_REFRESH},
                    {"TOUCH", TERM_REFRESH},
                    {"WRITE", TERM_REFRESH},
                    {"APPEND", TERM_REFRESH},
                    {"OVERWRITE", TERM_REFRESH},
                    {"BIG", TERM_REFRESH},
                    {"DEL", TERM_REFRESH},
                    {"REN", TERM_RESET},
                    {"RMDIR", TERM_RESET},
                    {"SELFTEST", TERM_RESET}};

    for (unsigned i = 0; i < sizeof commands / sizeof commands[0]; i++) {
        if (!TextEqual(cmd, commands[i].name))
            continue;
        if (sep)
            *q = ' ';
        FatShellCommand(cmd, output);
        return commands[i].result;
    }
    line("Unknown command. Type HELP or use the boot shell.", gold);
    return 0;
}

static void recall(int dir)
{
    if (!t.browse)
        append(t.draft, t.input);
    int b = t.browse + dir;
    if (b < 0 || b > t.saved)
        return;
    t.browse = b;
    append(t.input, b ? t.history[(t.historyNext + HISTORY - b) % HISTORY] : t.draft);
    t.pos = t.n = length(t.input);
}

static int controls(Button *b, int w, int s)
{
    const char *labels[] = {"Help", "Clear", "PgUp", "PgDn"};
    int compact = w < 160 * s;
    for (int i = 0; i < 4; i++) {
        int size = compact ? 31 : 39;
        Button a = {{(2 + i * (size + 1)) * s, 2 * s, size * s, 14 * s},
                    labels[i],
                    HELP + i,
                    i == 2   ? t.scroll < t.maxScroll
                    : i == 3 ? t.scroll > 0
                             : 1,
                    0};
        b[i] = a;
    }
    return compact ? 130 : 163;
}

static int page(int h, int s)
{
    int n = (h / s - 40) / 11;
    return n > 0 ? n : 1;
}

static void tool(int id, int rows)
{
    if (id == OLDER)
        t.scroll += rows;
    if (id == NEWER)
        t.scroll -= rows;
    if (id == CLEAR)
        t.count = t.start = t.scroll = 0;
    if (id == HELP) {
        t.scroll = 0;
        help();
    }
}

// 1 = input line, 2 = toolbar, 0 = full terminal
int TerminalDamage(WmEvent e, int down)
{
    int k = e.detail & 255;
    if (t.secret && e.type == WM_KEY && (k == 1 || k == 28))
        return 0;
    if (termDrag.held || e.type == WM_DOWN)
        return 0;
    if (e.type == WM_MOTION)
        return 2;
    (void)down;
    if (e.type == WM_KEY && !t.scroll && k != 28 && k != 73 && k != 81 &&
        !((e.detail & 512) && k == 38))
        return 1;
    return 0;
}

int TerminalEvent(Window *w, WmEvent e, int down)
{
    int s = w->scale, rows = page(w->box.h - 21 * s, s);
    int offset = t.maxScroll - t.scroll;
    if (vInput(
            vMake(w->box.w - 4 * s, 18 * s, w->box.h - 37 * s, s, rows + t.maxScroll, rows, offset),
            &termDrag, e, &offset)) {
        t.scroll = t.maxScroll - offset;
        return 0;
    }
    if (e.type == WM_FOCUS)
        FatPrompt(t.cwd);
    if (e.type == WM_BLUR || e.type == WM_MIN)
        t.buttons = (ButtonState){0};
    if (e.type == WM_DOWN || e.type == WM_UP || e.type == WM_MOTION) {
        Button b[4];
        controls(b, w->box.w - 4 * s, s);
        int hot = t.buttons.hot, pressed = t.buttons.pressed;
        int id = ButtonPointer(&t.buttons, b, 4, e.x, e.y, down);
        if (!id && hot == t.buttons.hot && pressed == t.buttons.pressed)
            return TERM_UNCHANGED;
        tool(id, rows);
    }
    if (e.type != WM_KEY)
        return 0;
    int key = e.detail, k = key & 255;
    if (t.secret) {
        if (k == 1) {
            TerminalCancelSecret();
            output("FTP login canceled");
            return 0;
        }
        if (k == 28) {
            execute();
            return 0;
        }
        if (k == 14 && t.n) {
            t.input[--t.n] = 0;
            t.pos = t.n;
            return 0;
        }
        char ch = DesktopChar(key);
        if (ch && !(key & 512) && t.n < 127) {
            t.input[t.n++] = ch;
            t.input[t.n] = 0;
            t.pos = t.n;
        }
        return 0;
    }
    if (k == 73 || k == 81) {
        tool(k == 73 ? OLDER : NEWER, rows);
        return 0;
    }
    t.scroll = 0;
    if (key & 512) {
        if (k == 38)
            tool(CLEAR, rows);
        if (k == 46 || k == 22) {
            t.input[0] = 0;
            t.browse = t.n = t.pos = 0;
        }
        if (k == 30)
            t.pos = 0;
        if (k == 18)
            t.pos = t.n;
        return 0;
    }
    if (k == 28) {
        int result = execute();
        t.n = t.pos = t.browse = 0;
        t.input[0] = 0;
        FatPrompt(t.cwd);
        return result;
    }
    if (k == 72 || k == 80) {
        recall(k == 72 ? 1 : -1);
        return 0;
    }
    if (k == 75) {
        if (t.pos)
            t.pos--;
        return 0;
    }
    if (k == 77) {
        if (t.pos < t.n)
            t.pos++;
        return 0;
    }
    if (k == 71) {
        t.pos = 0;
        return 0;
    }
    if (k == 79) {
        t.pos = t.n;
        return 0;
    }
    if (k == 14 || k == 83) {
        if (k == 14) {
            if (!t.pos)
                return 0;
            t.pos--;
        }
        if (t.pos < t.n) {
            for (int i = t.pos; i < t.n; i++)
                t.input[i] = t.input[i + 1];
            t.n--;
        }
        return 0;
    }
    char c = DesktopChar(key);
    if (c && t.n < LIMIT) {
        for (int i = t.n; i >= t.pos; i--)
            t.input[i + 1] = t.input[i];
        t.input[t.pos++] = c;
        t.n++;
    }
    return 0;
}

static void draw(const Framebuffer *f, int x, int y, int s, unsigned ink, const char *str, int cap)
{
    FontStyle st = {(unsigned)s, GfxRGB(f, ink), 0, 0};
    if (cap > 0)
        FontText(f, x * s, y * s, str, (unsigned)cap, st);
}

void TerminalPaint(Window *w, const Framebuffer *f)
{
    int s = w->scale, width = (int)f->width / s, h = (int)f->height / s;
    int cols = (width - 12) / 6, rows = page(f->height, s), total = 0;
    GfxFill(f, 0, 0, f->width, f->height, GfxRGB(f, 0x091825));
    GfxFill(f, 0, 0, f->width, 18 * s, GfxRGB(f, 0x1b3045));
    for (int i = 0; i < t.count; i++)
        total += 1 + (t.lines[(t.start + i) % LINES].length - 1) / cols;
    if (total > rows && cols > 2) {
        cols -= 2;
        total = 0;
        for (int i = 0; i < t.count; i++)
            total += 1 + (t.lines[(t.start + i) % LINES].length - 1) / cols;
    }
    t.maxScroll = total > rows ? total - rows : 0;
    if (t.scroll > t.maxScroll)
        t.scroll = t.maxScroll;
    if (t.scroll < 0)
        t.scroll = 0;
    Button b[4];
    int end = controls(b, f->width, s);
    for (int i = 0; i < 4; i++)
        ButtonPaint(f, s, b + i, &t.buttons);
    if (width - end > 103)
        draw(f, width - 101, 6, s, t.scroll ? gold : dim,
             t.scroll ? "Scrollback" : "MyOS  /  x86_64", 16);
    int skip = t.maxScroll - t.scroll, row = 0;
    /* Match immutable line IDs and wrap offsets. Only reuse the text
       strip, never the prompt, input cursor, title or scrollbar. */
#ifdef MYOS_SMP
    static unsigned long long previous[256], current[256];
    static unsigned oldGeneration;
    static int oldCount, oldCols, oldScale;
    static Line *visible[256];
    static int part[256];
    int cache = GpuBltActive() && rows <= 256 && cols > 0 &&
                (22 + rows * 11) * s <= (int)f->height - 16 * s &&
                (6 + 6 * cols) * s <= (int)f->width - 4 * s;
    if (cache) {
        for (int i = 0; i < t.count && row < rows; i++) {
            Line *a = &t.lines[(t.start + i) % LINES];
            int n = 1 + (a->length - 1) / cols;
            for (int j = 0; j < n && row < rows; j++) {
                if (skip) {
                    skip--;
                    continue;
                }
                current[row] = a->id * 4096 + (unsigned)j;
                visible[row] = a;
                part[row++] = j;
            }
        }
        int best = 0, at = 0, prior = 0, sw = cols * 6 * s;
        if (oldGeneration == GpuBltGeneration() && oldCols == cols && oldScale == s) {
            for (int i = 0; i < row; i++)
                for (int j = 0; j < oldCount; j++) {
                    if (current[i] != previous[j])
                        continue;
                    int n = 1;
                    while (i + n < row && j + n < oldCount && current[i + n] == previous[j + n])
                        n++;
                    if (n > best) {
                        best = n;
                        at = i;
                        prior = j;
                    }
                }
        }
        if (best < 3 ||
            !GpuTextCache(f, 6 * s, (22 + at * 11) * s, sw, best * 11 * s, prior * 11 * s, 0))
            best = 0;
        for (int i = 0; i < row; i++) {
            if (i < at || i >= at + best)
                draw(f, 6, 22 + i * 11, s, visible[i]->ink, visible[i]->text + part[i] * cols,
                     cols);
            previous[i] = current[i];
        }
        oldGeneration = GpuBltGeneration();
        oldCols = cols;
        oldScale = s;
        oldCount = (row && GpuTextCache(f, 6 * s, 22 * s, sw, row * 11 * s, 0, 1)) ? row : 0;
    } else
#endif
    {
        for (int i = 0; i < t.count && row < rows; i++) {
            Line *a = &t.lines[(t.start + i) % LINES];
            int n = 1 + (a->length - 1) / cols;
            for (int j = 0; j < n && row < rows; j++) {
                if (skip) {
                    skip--;
                    continue;
                }
                draw(f, 6, 22 + row * 11, s, a->ink, a->text + j * cols, cols);
                row++;
            }
        }
    }
    vDraw(f,
          vMake((int)f->width, 18 * s, (int)f->height - 16 * s, s, total, rows,
                t.maxScroll - t.scroll),
          &termDrag);
    cols = (width - 12) / 6;
    GfxFill(f, 0, (h - 16) * s, f->width, 16 * s, GfxRGB(f, 0x142d40));
    char prompt[3100];
    char *q = append(prompt, t.secret ? "FTP password" : t.cwd[0] ? t.cwd : "MyOS");
    q = append(q, " > ");
    if (t.secret) {
        for (int i = 0; i < t.n; i++)
            *q++ = '*';
        *q = 0;
    } else
        append(q, t.input);
    int prefix = length(prompt) - t.n, cursor = prefix + t.pos,
        offset = cursor >= cols ? cursor - cols + 1 : 0;
    draw(f, 6, h - 12, s, mint, prompt + offset, prefix - offset);
    int x = prefix > offset ? prefix - offset : 0;
    draw(f, 6 + x * 6, h - 12, s, t.n == LIMIT ? gold : white, prompt + offset + x, cols - x);
    if (w->active)
        GfxFill(f, (6 + 6 * (cursor - offset)) * s, (h - 13) * s, s, 10 * s, GfxRGB(f, mint));
}

int TerminalLaunchElf(int busy)
{
    if (busy) {
        line("Close the current Editor window first.", gold);
        return 0;
    }
    return PrepareEditorElf(t.file, output);
}

int TerminalSecret(void)
{
    return t.secret;
}

void TerminalCancelSecret(void)
{
    if (t.secret)
        FtpCancelPassword();
    volatile char *p = t.input;
    for (int i = 0; i <= LIMIT; i++)
        p[i] = 0;
    t.secret = t.n = t.pos = t.browse = 0;
}
