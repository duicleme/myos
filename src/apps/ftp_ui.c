#include "ftp_ui.h"
#include "scrollbar.h"
#include "ftp.h"
#include "desktop_char.h"
#include "graphics.h"
#include "font.h"
#include "ui.h"

static VDrag paneDrag[2];

static struct {
    char host[254], port[6], user[128], pass[128], local[1024], status[160], name[256],
        selected[256];
    FatItem items[FAT_BROWSER_LIMIT];
    FtpFilesPath filesPath;
    unsigned revision;
    int n, more, remoteRow, localRow, remoteTop, localTop, side, modal, field, changed, action,
        selectedFolder;
} u;

static const unsigned background = 0x091825, bar = 0x20384c, ink = 0xe0ecfa, mint = 0x65ead1,
                      gold = 0xffbd7c;

static int len(const char *s)
{
    int n = 0;
    while (s[n])
        n++;
    return n;
}

static void str(char *dst, int cap, const char *src)
{
    int n = 0;
    while (n + 1 < cap && src[n]) {
        dst[n] = src[n];
        n++;
    }
    dst[n] = 0;
}

static void wipe(char *p, int n)
{
    volatile char *v = p;
    while (n--)
        *v++ = 0;
}

static int same(const char *a, const char *b)
{
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

static void info(const char *s)
{
    if (same(s, "FAIL FTP operation") && u.status[0] == 'F' && u.status[1] == 'A' &&
        u.status[2] == 'I' && u.status[3] == 'L')
        return;
    str(u.status, sizeof u.status, s);
}

static int join(char *out, const char *parent, const char *name)
{
    int n = len(parent), m = len(name);
    if (!n || n + m + 2 > 1024)
        return 0;
    str(out, 1024, parent);
    if (out[n - 1] != '/')
        out[n++] = '/';
    str(out + n, 1024 - n, name);
    return 1;
}

/* Negative indices are UI-only. File actions always require index >= 0. */
enum { NO_ROW = -3, CURRENT_ROW = -2, PARENT_ROW = -1, NAV_ROWS = 2 };

static int localList(void)
{
    unsigned dir;
    u.n = 0;
    u.more = 0;
    u.localRow = NO_ROW;
    u.localTop = 0;
    if (FatDirectory(u.local, &dir)) {
        int n = FatBrowse(dir, u.items, &u.more);
        if (n >= 0) {
            u.n = n;
            return 1;
        }
    }
    info("Cannot read local folder - try Up or Files");
    return 0;
}

static void listed(void)
{
    u.remoteRow = NO_ROW;
    u.remoteTop = 0;
    u.revision = FtpRevision();
}

static void button(const Framebuffer *, int, int, int, int, const char *, int);
static void fill(const Framebuffer *, int, int, int, int, int, unsigned);
static void draw(const Framebuffer *, int, int, int, int, unsigned, const char *);
#include "ftp_job.inc"

static void remoteList(void)
{
    u.remoteRow = NO_ROW;
    u.remoteTop = 0;
    if (FtpConnected()) {
        info("Listing server directory");
        (void)FtpRun(FTP_LIST, 0, 0, info);
    }
    u.revision = FtpRevision();
}

static void refreshBoth(void)
{
    int ok = localList();
    if (FtpConnected())
        remoteList();
    else if (ok)
        info("Local folder refreshed");
    if (!ok)
        info("Cannot read local folder - try Up or Files");
}

static int useFilesPath(void)
{
    char path[1024];
    unsigned dir;
    if (!u.filesPath || !u.filesPath(path) || !FatDirectory(path, &dir))
        return 0;
    str(u.local, sizeof u.local, path);
    return 1;
}

void FtpUiStart(FtpFilesPath filesPath)
{
    u.filesPath = filesPath;
    paneDrag[0].held = paneDrag[1].held = 0;
    u.modal = 0;
    u.field = 0;
    u.changed = 0;
    u.remoteRow = NO_ROW;
    u.remoteTop = 0;
    u.side = 0;
    str(u.port, sizeof u.port, "21");
    wipe(u.pass, sizeof u.pass);
    if (!useFilesPath() && (!FatPrompt(u.local) || u.local[0] != '/'))
        str(u.local, sizeof u.local, "/");
    u.revision = FtpRevision();
    info("Connect to an FTP server");
    localList();
    if (FtpConnected())
        remoteList();
}

void FtpUiClose(void)
{
    FtpUiCancel();
    while (job.active)
        FtpUiTick();
    wipe(u.pass, sizeof u.pass);
    u.modal = 0;
    FtpLogout();
}

int FtpUiModal(void)
{
    return u.modal != 0;
}

int FtpUiDiskChanged(void)
{
    int c = u.changed;
    u.changed = 0;
    return c;
}

static void fill(const Framebuffer *f, int s, int x, int y, int w, int h, unsigned rgb)
{
    if (w > 0 && h > 0)
        GfxFill(f, x * s, y * s, w * s, h * s, GfxRGB(f, rgb));
}

static void draw(const Framebuffer *f, int s, int x, int y, int w, unsigned rgb, const char *text)
{
    FontStyle style = {(unsigned)s, GfxRGB(f, rgb), 0, 0};
    if (w >= 6)
        FontText(f, x * s, y * s, text, (unsigned)(w / 6), style);
}

static int rows(int h)
{
    int n = (h - 95) / 12;
    return n > 0 ? n : 1;
}

static void button(const Framebuffer *f, int s, int x, int y, int w, const char *label, int enabled)
{
    fill(f, s, x, y, w, 15, enabled ? bar : 0x13283a);
    draw(f, s, x + 3, y + 3, w - 5, enabled ? ink : 0x72889a, label);
}

static char *field(int n)
{
    return n == 0 ? u.host : n == 1 ? u.port : n == 2 ? u.user : u.pass;
}

static int fieldcap(int n)
{
    return n == 0   ? (int)sizeof u.host
           : n == 1 ? (int)sizeof u.port
           : n == 2 ? (int)sizeof u.user
                    : (int)sizeof u.pass;
}

void FtpUiPaint(Window *w, const Framebuffer *f)
{
    int s = w->scale, ww = (int)f->width / s, h = (int)f->height / s, mid = ww / 2;
    fill(f, s, 0, 0, ww, h, background);
    if (ww < 220 || h < 136) {
        draw(f, s, 4, 4, ww - 8, mint, "Enlarge FTP window");
        return;
    }
    if (u.modal == 1) {
        draw(f, s, 8, 7, ww - 16, mint, "FTP login (plaintext / trusted LAN only)");
        const char *labels[] = {"Server", "Port", "User", "Password"};
        for (int i = 0; i < 4; i++) {
            int y = 23 + 19 * i;
            draw(f, s, 8, y + 3, 55, ink, labels[i]);
            fill(f, s, 65, y, ww - 73, 16, i == u.field ? 0x28566a : bar);
            char mask[128];
            const char *p = field(i);
            if (i == 3) {
                int n = len(p);
                for (int j = 0; j < n; j++)
                    mask[j] = '*';
                mask[n] = 0;
                p = mask;
            }
            int show = (ww - 81) / 6, n = len(p);
            if (n > show)
                p += n - show;
            draw(f, s, 69, y + 3, ww - 81, ink, p);
        }
        button(f, s, 8, 101, 60, "Connect", 1);
        button(f, s, 73, 101, 60, "Cancel", 1);
        if (h > 132)
            draw(f, s, 8, 121, ww - 16, gold, u.status);
        return;
    }
    if (u.modal == 2) {
        draw(f, s, 8, 15, ww - 16, gold, "Upload to the server?");
        draw(f, s, 8, 32, ww - 16, ink, "STOR may overwrite an existing file.");
        if (u.localRow >= 0 && u.localRow < u.n)
            draw(f, s, 8, 49, ww - 16, mint, u.items[u.localRow].name);
        button(f, s, 8, 72, 60, "Upload", 1);
        button(f, s, 73, 72, 60, "Cancel", 1);
        return;
    }
    if (u.modal == 3) {
        const char *title = u.action == FTP_MKDIR    ? "New server directory"
                            : u.action == FTP_RENAME ? "Rename server item"
                                                     : "Delete server item?";
        draw(f, s, 8, 8, ww - 16, mint, title);
        if (u.action != FTP_MKDIR)
            draw(f, s, 8, 26, ww - 16, ink, u.selected);
        if (u.action == FTP_MKDIR || u.action == FTP_RENAME) {
            fill(f, s, 8, 44, ww - 16, 18, bar);
            const char *p = u.name;
            int cap = (ww - 24) / 6;
            if (len(p) > cap)
                p += len(p) - cap;
            draw(f, s, 12, 49, ww - 24, ink, p);
        } else
            draw(f, s, 8, 44, ww - 16, gold, "This removes the server item.");
        button(f, s, 8, 72, 60, "OK", 1);
        button(f, s, 73, 72, 60, "Cancel", 1);
        draw(f, s, 8, 100, ww - 16, gold, u.status);
        return;
    }
    if (u.revision != FtpRevision()) {
        u.revision = FtpRevision();
        u.remoteRow = NO_ROW;
        u.remoteTop = 0;
    }
    int n, more;
    const FtpItem *remote = FtpItems(&n, &more);
    int connected = FtpConnected();
    button(f, s, 2, 2, 52, connected ? "Logout" : "Connect", 1);
    button(f, s, 56, 2, 49, "Refresh", 1);
    button(f, s, 107, 2, 61, "Download",
           connected && u.remoteRow >= 0 && u.remoteRow < n && !remote[u.remoteRow].folder);
    button(f, s, 170, 2, 43, "Upload",
           connected && u.localRow >= 0 && u.localRow < u.n && !u.items[u.localRow].folder);
    if (ww >= 260)
        button(f, s, 215, 2, 43, "Files", 1);
    if (ww > 320)
        draw(f, s, 262, 5, ww - 265, mint, connected ? FtpHost() : "Offline");
    for (int side = 0; side < 2; side++) {
        int x = side ? mid : 0, width = side ? ww - mid : mid;
        fill(f, s, x + 2, 20, width - 4, 14, side == u.side ? 0x28606b : bar);
        draw(f, s, x + 5, 23, width - 39, mint, side ? "Local / MyOS" : "Server / FTP");
        button(f, s, x + width - 30, 20, 28, "Up", side || connected);
        draw(f, s, x + 5, 37, width - (width >= 160 ? 74 : 10), ink,
             side        ? u.local
             : connected ? FtpPath()
                         : "Not connected");
        if (width >= 160)
            draw(f, s, x + width - 65, 37, 62, mint, "Bytes");
        int count = side ? u.n : n, top = side ? u.localTop : u.remoteTop,
            sel = side ? u.localRow : u.remoteRow;
        if (side || connected)
            count += NAV_ROWS;
        top = count <= rows(h) ? 0 : vClamp(top, count - rows(h));
        if (side)
            u.localTop = top;
        else
            u.remoteTop = top;
        VBar scroll =
            vMake((x + width) * s, 49 * s, (49 + rows(h) * 12) * s, s, count, rows(h), top);
        int listW = width - scroll.w / s;
        for (int r = 0; r < rows(h) && r + top < count; r++) {
            int i = r + top - NAV_ROWS, y = 49 + r * 12;
            const char *name = i == CURRENT_ROW  ? "."
                               : i == PARENT_ROW ? ".."
                               : side            ? u.items[i].name
                                                 : remote[i].name;
            int folder = i < 0 ? 1 : side ? u.items[i].folder : remote[i].folder;
            fill(f, s, x + 2, y, width - 4, 11,
                 i == sel  ? 0x25667a
                 : (r & 1) ? 0x122636
                           : 0x0c1d2a);
            draw(f, s, x + 5, y + 2, 12, folder ? gold : ink, folder ? "D" : "F");
            int nameWidth = listW - 23;
            if (!folder && width >= 160) {
                unsigned size = side ? u.items[i].size : remote[i].size;
                char num[11];
                int z = 10;
                num[z] = 0;
                do {
                    num[--z] = (char)('0' + size % 10);
                    size /= 10;
                } while (size);
                draw(f, s, x + listW - 65, y + 2, 62, ink, num + z);
                nameWidth -= 64;
            }
            draw(f, s, x + 18, y + 2, nameWidth, folder ? gold : ink, name);
        }
        vDraw(f, scroll, &paneDrag[side]);
        if (side ? u.more : more)
            draw(f, s, x + 5, h - 45, width - 10, gold,
                 side ? "First 512 entries" : "First 256 entries");
        if (side || width >= 195) {
            button(f, s, x + width - 62, h - 34, 28, "Pg^", top > 0);
            button(f, s, x + width - 32, h - 34, 29, "Pgv", top + rows(h) < count);
        }
    }
    if (job.active) {
        progressBar(f, s, ww, h);
        return;
    }
    if (mid >= 182) {
        button(f, s, 2, h - 34, 35, "Mkdir", connected);
        button(f, s, 39, h - 34, 43, "Rename", connected && u.remoteRow >= 0 && u.remoteRow < n);
        button(f, s, 84, h - 34, 43, "Delete", connected && u.remoteRow >= 0 && u.remoteRow < n);
    } else {
        // On narrow windows use compact operation labels and keyboard paging.
        button(f, s, 2, h - 34, 31, "New", connected);
        button(f, s, 35, h - 34, 31, "Ren", connected && u.remoteRow >= 0 && u.remoteRow < n);
        button(f, s, 68, h - 34, 31, "Del", connected && u.remoteRow >= 0 && u.remoteRow < n);
    }
    fill(f, s, mid - 1, 20, 1, h - 39, bar);
    fill(f, s, 0, h - 14, ww, 14, bar);
    draw(f, s, 4, h - 11, ww - 8, ink, u.status);
}

static void upLocal(void);

static void enterLocal(int i)
{
    if (i == CURRENT_ROW) {
        localList();
        return;
    }
    if (i == PARENT_ROW) {
        upLocal();
        return;
    }
    char path[1024];
    if (i >= 0 && i < u.n && u.items[i].folder && join(path, u.local, u.items[i].name)) {
        str(u.local, sizeof u.local, path);
        localList();
    }
}

static void upLocal(void)
{
    int n = len(u.local);
    while (n > 1 && u.local[n - 1] == '/')
        n--;
    while (n > 1 && u.local[n - 1] != '/')
        n--;
    if (n > 1)
        n--;
    u.local[n] = 0;
    localList();
}

static void enterRemote(int i)
{
    if (!FtpConnected())
        return;
    if (i == CURRENT_ROW) {
        remoteList();
        return;
    }
    if (i == PARENT_ROW) {
        const char *path = FtpPath();
        if (path[0] == '/' && !path[1]) {
            listed();
            return;
        }
        if (FtpRunList(FTP_CD, "..", 0, info))
            listed();
        return;
    }
    int n, m;
    const FtpItem *a = FtpItems(&n, &m);
    if (i >= 0 && i < n && a[i].folder && FtpRunList(FTP_CD, a[i].name, 0, info))
        listed();
}

static void transfer(int upload)
{
    int n, m;
    const FtpItem *a = FtpItems(&n, &m);
    if (!FtpConnected()) {
        info("Connect first");
        return;
    }
    char path[1024];
    info(upload ? "Uploading" : "Downloading");
    if (upload) {
        int i = u.localRow;
        if (i < 0 || i >= u.n || u.items[i].folder)
            return;
        if (join(path, u.local, u.items[i].name))
            queueTransfer(1, path, u.items[i].name);
    } else {
        int i = u.remoteRow;
        if (i < 0 || i >= n || a[i].folder)
            return;
        if (join(path, u.local, a[i].name))
            queueTransfer(0, path, a[i].name);
    }
}

static void login(void)
{
    unsigned port = 0;
    int ok = 1;
    for (int i = 0; u.port[i]; i++) {
        if (u.port[i] < '0' || u.port[i] > '9') {
            ok = 0;
            break;
        }
        port = port * 10 + (unsigned)(u.port[i] - '0');
    }
    if (!ok || !port || port > 65535) {
        info("Invalid port");
        return;
    }
    info("Logging in");
    ok = FtpLoginList(u.host, port, u.user, u.pass, info);
    wipe(u.pass, sizeof u.pass);
    if (ok) {
        u.modal = 0;
        listed();
    } else
        u.field = 3;
}

static void moveRow(int delta, int height)
{
    int n, m;
    FtpItems(&n, &m);
    int *row = u.side ? &u.localRow : &u.remoteRow, *top = u.side ? &u.localTop : &u.remoteTop,
        count = u.side ? u.n : n;
    if (!u.side && !FtpConnected())
        return;
    *row += delta;
    if (*row < CURRENT_ROW)
        *row = CURRENT_ROW;
    if (*row >= count)
        *row = count - 1;
    int visual = *row + NAV_ROWS;
    if (visual < *top)
        *top = visual;
    if (visual >= *top + rows(height))
        *top = visual - rows(height) + 1;
}

static void remoteOp(int action)
{
    int n, m;
    const FtpItem *a = FtpItems(&n, &m);
    if (!FtpConnected())
        return;
    u.action = action;
    u.name[0] = u.selected[0] = 0;
    if (action != FTP_MKDIR) {
        if (u.remoteRow < 0 || u.remoteRow >= n)
            return;
        str(u.selected, sizeof u.selected, a[u.remoteRow].name);
        u.selectedFolder = a[u.remoteRow].folder;
        if (action == FTP_RENAME)
            str(u.name, sizeof u.name, u.selected);
    }
    u.modal = 3;
    info(action == FTP_MKDIR    ? "Enter directory name"
         : action == FTP_RENAME ? "Edit name (Backspace)"
                                : "Confirm deletion");
}

static void remoteApply(void)
{
    int action = u.action, ok;
    if (action == FTP_MKDIR || action == FTP_RENAME) {
        if (!u.name[0]) {
            info("Name required");
            return;
        }
        for (int i = 0; u.name[i]; i++)
            if (u.name[i] == '/') {
                info("Enter a single name, not a path");
                return;
            }
        if ((u.name[0] == '.' && !u.name[1]) ||
            (u.name[0] == '.' && u.name[1] == '.' && !u.name[2])) {
            info("Invalid name");
            return;
        }
    }
    info("FTP server operation");
    if (action == FTP_MKDIR)
        ok = FtpRunList(action, u.name, 0, info);
    else if (action == FTP_RENAME)
        ok = FtpRunList(action, u.selected, u.name, info);
    else
        ok = FtpRunList(u.selectedFolder ? FTP_RMDIR : FTP_DELETE, u.selected, 0, info);
    if (ok) {
        u.modal = 0;
        listed();
    }
}

int FtpUiEvent(Window *w, WmEvent e)
{
    int s = w->scale, ww = (w->box.w - 4 * s) / s, h = (w->box.h - 21 * s) / s;
    if (!u.modal && ww >= 220 && h >= 136) {
        int n, more;
        FtpItems(&n, &more);
        for (int side = 0; side < 2; side++) {
            int *pos = side ? &u.localTop : &u.remoteTop;
            int total = side ? u.n + NAV_ROWS : FtpConnected() ? n + NAV_ROWS : 0;
            if (vInput(vMake((side ? ww : ww / 2) * s, 49 * s, (49 + rows(h) * 12) * s, s, total,
                             rows(h), *pos),
                       paneDrag + side, e, pos)) {
                u.side = side;
                return 1;
            }
        }
    }
    if (job.active) {
        if ((e.type == WM_KEY && (e.detail & 255) == 66) ||
            (e.type == WM_DOWN && (e.detail & 1) && e.x / s >= ww - 52 && e.x / s < ww - 3 &&
             e.y / s >= h - 34 && e.y / s < h - 19))
            FtpUiCancel();
        return 1;
    }
    if (e.type == WM_BLUR && (u.modal == 2 || u.modal == 3)) {
        u.modal = 0;
        info("Canceled");
        return 1;
    }
    if (e.type == WM_FOCUS) {
        localList();
        if (u.revision != FtpRevision()) {
            u.revision = FtpRevision();
            u.remoteRow = NO_ROW;
            u.remoteTop = 0;
        }
        return 1;
    }
    if (e.type == WM_RESIZE)
        return 1;
    if (u.revision != FtpRevision()) {
        u.revision = FtpRevision();
        u.remoteRow = NO_ROW;
        u.remoteTop = 0;
        if (u.modal == 2 || u.modal == 3) {
            u.modal = 0;
            info("FTP session changed");
            return 1;
        }
    }
    if (e.type != WM_DOWN && e.type != WM_KEY)
        return 0;
    if (ww < 220 || h < 136)
        return 0;
    if (e.type == WM_KEY) {
        int key = e.detail, k = key & 255;
        if (u.modal == 1) {
            if (k == 1) {
                wipe(u.pass, sizeof u.pass);
                u.modal = 0;
            } else if (k == 15 || k == 80)
                u.field = (u.field + 1) % 4;
            else if (k == 72)
                u.field = (u.field + 3) % 4;
            else if (k == 28)
                login();
            else {
                char *p = field(u.field);
                int n = len(p);
                if (k == 14) {
                    if (n)
                        p[n - 1] = 0;
                } else {
                    char c = DesktopChar(key);
                    if (c && !(key & 512) && n + 1 < fieldcap(u.field)) {
                        p[n] = c;
                        p[n + 1] = 0;
                    }
                }
            }
        } else if (u.modal == 2) {
            if (k == 28) {
                u.modal = 0;
                transfer(1);
            } else if (k == 1) {
                u.modal = 0;
                info("Canceled");
            }
        } else if (u.modal == 3) {
            if (k == 1) {
                u.modal = 0;
                info("Canceled");
            } else if (k == 28)
                remoteApply();
            else if (u.action == FTP_MKDIR || u.action == FTP_RENAME) {
                int n = len(u.name);
                if (k == 14) {
                    if (n)
                        u.name[n - 1] = 0;
                } else {
                    char c = DesktopChar(key);
                    if (c && !(key & 512) && n < 255) {
                        u.name[n] = c;
                        u.name[n + 1] = 0;
                    }
                }
            }
        } else if (k == 75 || k == 77)
            u.side = k == 77;
        else if (k == 72 || k == 80 || k == 73 || k == 81)
            moveRow(k == 72 ? -1 : k == 80 ? 1 : k == 73 ? -rows(h) : rows(h), h);
        else if (k == 28) {
            if (u.side)
                enterLocal(u.localRow);
            else
                enterRemote(u.remoteRow);
        } else if (k == 14) {
            if (u.side)
                upLocal();
            else
                enterRemote(PARENT_ROW);
        } else if (k == 63) {
            refreshBoth();
        }
        return 1;
    }
    if (!(e.detail & 1) || e.x < 0 || e.y < 0)
        return 0;
    int x = e.x / s, y = e.y / s;
    if (u.modal == 1) {
        if (y >= 23 && y < 99)
            u.field = (y - 23) / 19;
        else if (y >= 101 && y < 116) {
            if (x >= 8 && x < 68)
                login();
            else if (x >= 73 && x < 133) {
                wipe(u.pass, sizeof u.pass);
                u.modal = 0;
            }
        }
        return 1;
    }
    if (u.modal == 2) {
        if (y >= 72 && y < 87) {
            u.modal = 0;
            if (x >= 8 && x < 68)
                transfer(1);
            else
                info("Canceled");
        }
        return 1;
    }
    if (u.modal == 3) {
        if (y >= 72 && y < 87) {
            if (x >= 8 && x < 68)
                remoteApply();
            else if (x >= 73 && x < 133) {
                u.modal = 0;
                info("Canceled");
            }
        }
        return 1;
    }
    if (y < 19) {
        if (x < 54) {
            if (FtpConnected()) {
                FtpLogout();
                u.revision = FtpRevision();
                info("FTP logged out");
                u.remoteRow = NO_ROW;
                u.remoteTop = 0;
            } else {
                u.modal = 1;
                u.field = 0;
                wipe(u.pass, sizeof u.pass);
            }
        } else if (x < 105) {
            refreshBoth();
        } else if (x < 168)
            transfer(0);
        else if (x < 213) {
            if (FtpConnected() && u.localRow >= 0 && u.localRow < u.n &&
                !u.items[u.localRow].folder)
                u.modal = 2;
        } else if (ww >= 260 && x >= 215 && x < 258) {
            if (!useFilesPath())
                info("Open a readable folder in Files first");
            else if (localList()) {
                u.side = 1;
                info("Local folder copied from Files");
            }
        }
        return 1;
    }
    u.side = x >= ww / 2;
    int edge = u.side ? ww : ww / 2;
    if (y >= h - 34 && y < h - 19) {
        if (!u.side && x < (ww / 2 >= 182 ? 127 : 99)) {
            int unit = ww / 2 >= 182 ? 0 : 1;
            int action = x < (unit ? 34 : 38)   ? FTP_MKDIR
                         : x < (unit ? 67 : 83) ? FTP_RENAME
                                                : FTP_DELETE;
            remoteOp(action);
        } else if ((u.side || ww / 2 >= 195) && x >= edge - 62)
            moveRow(x < edge - 32 ? -rows(h) : rows(h), h);
    } else if (y >= 20 && y < 35 && x >= edge - 30) {
        if (u.side)
            upLocal();
        else
            enterRemote(PARENT_ROW);
    } else if (y >= 49 && y < 49 + rows(h) * 12) {
        int n, m;
        FtpItems(&n, &m);
        int *row = u.side ? &u.localRow : &u.remoteRow;
        if (!u.side && !FtpConnected())
            return 1;
        int i = (y - 49) / 12 - NAV_ROWS + (u.side ? u.localTop : u.remoteTop);
        if (i < (u.side ? u.n : n)) {
            if (*row == i) {
                if (u.side)
                    enterLocal(i);
                else
                    enterRemote(i);
            } else
                *row = i;
        }
    }
    return 1;
}
