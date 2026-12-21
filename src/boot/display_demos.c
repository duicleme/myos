#include "boot_display.h"
#include "cursor.h"
#include "mouse.h"
#include "font.h"
#include "graphics.h"

static unsigned zoom, leftEdge, topEdge;

void CanvasStart(void)
{
    const Framebuffer *f = BootFramebuffer();
    zoom = f->width / 500;
    if (zoom > f->height / 310)
        zoom = f->height / 310;
    if (!zoom)
        zoom = 1;
    if (f->width < 480 || f->height < 310) {
        zoom = 0;
        return;
    }
    leftEdge = (f->width - 480 * zoom) / 2;
    topEdge = (f->height - 270 * zoom) / 2;
    FillRect(f, 0, 0, f->width, f->height, GfxRGB(f, 0x080919));
    DrawText(f, "MYOS  /  ELF64                         RING 3", leftEdge, topEdge - 16 * zoom,
             zoom, GfxRGB(f, 0xacc4f4), 48);
    DrawText(f, "SPACE  PALETTE                       ESC  EXIT", leftEdge, topEdge + 278 * zoom,
             zoom, GfxRGB(f, 0xacc4f4), 48);
}

void CanvasShow(const unsigned *src, unsigned night)
{
    const Framebuffer *f = BootFramebuffer();
    if (!zoom)
        return;
    for (unsigned y = 0; y < 270; y++) {
        unsigned row[480];
        for (unsigned x = 0; x < 480; x++) {
            unsigned c = *src++;
            row[x] = f->redMask == 0xff0000 ? c
                     : f->redMask == 255    ? ((c & 255) << 16) | (c & 0xff00) | ((c >> 16) & 255)
                                            : GfxRGB(f, c);
        }
        for (unsigned dy = 0; dy < zoom; dy++) {
            volatile unsigned *dst = f->pixels + (topEdge + y * zoom + dy) * f->stride + leftEdge;
            for (unsigned x = 0; x < 480; x++)
                for (unsigned k = 0; k < zoom; k++)
                    *dst++ = row[x];
        }
    }
    FillRect(f, leftEdge + 370 * zoom, topEdge - 16 * zoom, 110 * zoom, 8 * zoom,
             GfxRGB(f, 0x080919));
    DrawText(f, night ? "02  /  MOONLIGHT" : "01  /  AFTERGLOW", leftEdge + 370 * zoom,
             topEdge - 16 * zoom, zoom, GfxRGB(f, 0xffc795), 18);
}

void GfxDemo(unsigned char (*scan)(void))
{
    const Framebuffer *f = BootFramebuffer();
    int w = (int)f->width, h = (int)f->height;
    int u = w / 32 < h / 20 ? w / 32 : h / 20;
    if (u < 4)
        return;
    int x = (w - 29 * u) / 2, y = (h - 18 * u) / 2;
    unsigned mint = GfxRGB(f, 0x55eed1), white = GfxRGB(f, 0xeaf2ff);
    unsigned gold = GfxRGB(f, 0xffaa62), blue = GfxRGB(f, 0x779aff);
    unsigned scale = (unsigned)(u / 5 + 1);
    GfxFill(f, 0, 0, w, h, GfxRGB(f, 0x091324));
    DrawText(f, "23 / 2D GRAPHICS", x, y, scale, white, 24);
    for (int i = 0; i < 3; i++) {
        int l = x + i * 10 * u;
        GfxFill(f, l, y + 4 * u, 9 * u, 10 * u, GfxRGB(f, 0x152944));
        for (int j = 0; j < 64; j++)
            GfxPixel(f, l + (j * 37) % (9 * u), y + 4 * u + (j * 51) % (10 * u),
                     GfxRGB(f, 0x395372));
    }
    int cy = y + 9 * u;
    for (int j = 0; j <= 16; j++) {
        GfxLine(f, x + u, cy - 3 * u + j * 6 * u / 16, x + u + j * 7 * u / 16, cy + 3 * u, mint);
        GfxLine(f, x + 8 * u, cy + 3 * u - j * 6 * u / 16, x + 8 * u - j * 7 * u / 16, cy - 3 * u,
                blue);
    }
    GfxFill(f, x + 12 * u, cy - 3 * u, 4 * u, 4 * u, blue);
    GfxFill(f, x + 13 * u, cy - 2 * u, 4 * u, 4 * u, mint);
    GfxRect(f, x + 14 * u, cy - u, 4 * u, 4 * u, white);
    GfxCircle(f, x + 24 * u, cy, 3 * u, blue, 0);
    GfxCircle(f, x + 24 * u, cy, 2 * u, gold, 1);
    GfxCircle(f, x + 26 * u, cy - 2 * u, u / 2, white, 1);
    unsigned footer = (unsigned)(u / 8);
    if (!footer)
        footer = 1;
    DrawText(f, BootDisplaySize(), x + 29 * u - 102 * footer, y + 16 * u, footer, white, 17);
    DrawText(f, "ESC / SHELL", x, y + 16 * u, footer, mint, 11);
    while (scan() != 1) {
    }
}

void FontDemo(unsigned char (*scan)(void))
{
    const Framebuffer *f = BootFramebuffer();
    int w = (int)f->width, h = (int)f->height;
    int z = w / 222 < h / 138 ? w / 222 : h / 138;
    if (!z)
        return;
    int x = (w - 192 * z) / 2, y = (h - 120 * z) / 2;
    unsigned bg = GfxRGB(f, 0x091324), mint = GfxRGB(f, 0x55eed1);
    unsigned white = GfxRGB(f, 0xeaf2ff), gold = GfxRGB(f, 0xffb670);
    FontStyle normal = {(unsigned)z, white, bg, 0};
    FontStyle title = {2u * z, mint, bg, 0};
    FontStyle label = {(unsigned)z, bg, gold, 1};
    GfxFill(f, 0, 0, w, h, bg);
    FontText(f, x, y, "24 / Font output", 16, title);
    FontText(f, x + 90 * z, y + 22 * z, BootDisplaySize(), 17, normal);
    FontText(f, x, y + 22 * z, " ASCII 32-126 ", 32, label);
    GfxFill(f, x - 3 * z, y + 34 * z, 198 * z, 35 * z, GfxRGB(f, 0x172b45));
    for (int i = 0; i < 95; i++)
        FontChar(f, x + i % 32 * 6 * z, y + (37 + i / 32 * 11) * z, (unsigned char)(32 + i),
                 normal);
    title.scale = 3u * z;
    title.ink = gold;
    FontText(f, x, y + 75 * z, "MyOS  Aa09", 10, title);
    FontText(f, x, y + 101 * z, "/EFI/BOOT/BOOTX64.EFI\nESC  Return to shell", 32, normal);
    while (scan() != 1) {
    }
}

void TestFont2(unsigned char (*scan)(void))
{
    FontScaleTest(BootFramebuffer());
    while (scan() != 1) {
    }
}

static void PointerCanvas(const Framebuffer *f, int s)
{
    int w = (int)f->width, h = (int)f->height;
    unsigned grid = GfxRGB(f, 0x1c354c);
    GfxFill(f, 0, 15 * s, w, h - 30 * s, GfxRGB(f, 0x102338));
    for (int i = w / 2 % (20 * s); i < w; i += 20 * s)
        GfxFill(f, i, 15 * s, 1, h - 30 * s, grid);
    for (int i = h / 2; i < h - 15 * s; i += 20 * s) {
        GfxFill(f, 0, i, w, 1, grid);
        GfxFill(f, 0, h - i, w, 1, grid);
    }
    for (int j = 1; j <= 3; j++) {
        int x = w * j / 4, y = h / 2, r = h / 10;
        unsigned ink = GfxRGB(f, j == 1 ? 0x55eed1 : j == 2 ? 0x829fff : 0xffb670);
        GfxCircle(f, x, y, r, ink, 0);
        GfxCircle(f, x, y, r * 2 / 3, ink, 0);
        GfxCircle(f, x, y, r / 4, ink, 1);
    }
}

static void PointerInfo(const Framebuffer *f, int s, int x, int y, int l, int r)
{
    char line[] = "X 0000  Y 0000  L 0  R 0";
    for (int i = 3; i >= 0; i--) {
        line[2 + i] = (char)('0' + x % 10);
        line[10 + i] = (char)('0' + y % 10);
        x /= 10;
        y /= 10;
    }
    line[18] = (char)('0' + l);
    line[23] = (char)('0' + r);
    FontStyle st = {(unsigned)s, GfxRGB(f, 0xeaf2ff), GfxRGB(f, 0x091324), 1};
    FontText(f, (int)f->width - 148 * s, 4 * s, line, 24, st);
}

int MouseTest(void)
{
    static Cursor c;
    const Framebuffer *f = BootFramebuffer();
    int w = (int)f->width, h = (int)f->height;
    int s = w >= 1500 ? 3 : w >= 720 ? 2 : 1;
    int size = w >= 2160 ? 3 : w >= 1024 ? 2 : 1;
    int l = 0, r = 0;
    unsigned white = GfxRGB(f, 0xffffff), mint = GfxRGB(f, 0x55eed1);
    FontStyle st = {(unsigned)s, mint, 0, 0};
    MouseEvent e;
    if (!PointerStart()) {
        PointerStop();
        return 0;
    }
    GfxFill(f, 0, 0, w, h, GfxRGB(f, 0x091324));
    FontText(f, 4 * s, 4 * s, "25 / PS2 CURSOR", 15, st);
    FontText(f, 4 * s, h - 11 * s, "LEFT MARK    RIGHT CLEAR    ESC SHELL", 40, st);
    PointerCanvas(f, s);
    PointerInfo(f, s, w / 2, h / 2, 0, 0);
    CursorShow(&c, f, w / 2, h / 2, size, white);
    while (PointerRead(&e)) {
        int x = c.x + e.dx, y = c.y + e.dy;
        if (x < 0)
            x = 0;
        if (x >= w)
            x = w - 1;
        if (y < 0)
            y = 0;
        if (y >= h)
            y = h - 1;
        if (x == c.x && y == c.y && l == e.left && r == e.right)
            continue;
        CursorHide(&c);
        if (e.right && !r)
            PointerCanvas(f, s);
        else if (e.left && !l && !e.right && y >= 20 * s && y < h - 20 * s) {
            GfxCircle(f, x, y, 5 * s, white, 0);
            GfxCircle(f, x, y, 2 * s, mint, 1);
        }
        l = e.left;
        r = e.right;
        PointerInfo(f, s, x, y, l, r);
        CursorShow(&c, f, x, y, size, l ? mint : r ? GfxRGB(f, 0xffb670) : white);
    }
    CursorHide(&c);
    PointerStop();
    return 1;
}
