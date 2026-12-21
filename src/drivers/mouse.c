#include "desktop_keys.h"
#include "smp.h"
#include "sound.h"
#include "player.h"
#include "gpu.h"
#include "ftp_ui.h"
#include "mouse.h"
#include "cursor.h"

#include <intrin.h>

volatile unsigned MouseHead, MouseTail;
volatile unsigned char MouseQueue[256];
void WaitForMouse(void);

static int WritePort(unsigned short port, unsigned char data)
{
    for (int i = 0; i < 300000; ++i) {
        if (!(__inbyte(0x64) & 2)) {
            __outbyte(port, data);
            return 1;
        }
        _mm_pause();
    }
    return 0;
}

static int Command(unsigned char value)
{
    for (int retry = 0; retry < 3; ++retry) {
        if (!WritePort(0x64, 0xd4) || !WritePort(0x60, value))
            return 0;
        for (int i = 0; i < 500000; ++i) {
            unsigned char status = __inbyte(0x64);
            if (status & 1) {
                unsigned char data = __inbyte(0x60);
                if ((status & 0xe0) != 0x20)
                    continue;
                if (data == 0xfa)
                    return 1;
                if (data == 0xfe)
                    break;
            }
            _mm_pause();
        }
    }
    return 0;
}

static int ResetMouse(void)
{
    // Firmware may leave wheel mode active. Require standard ID 00.
    if (!Command(0xff))
        return 0;
    int bat = 0;
    for (unsigned i = 0; i < 8000000; ++i) {
        unsigned char status = __inbyte(0x64);
        if (status & 1) {
            unsigned char value = __inbyte(0x60);
            if ((status & 0xe0) != 0x20)
                continue;
            if (bat)
                return value == 0;
            if (value != 0xaa)
                return 0;
            bat = 1;
        }
        _mm_pause();
    }
    return 0;
}

int InitializeMouse(void)
{
    // Stop the keyboard after Enter. Drain any pending break codes.
    if (!WritePort(0x64, 0xad) || !WritePort(0x64, 0xa7))
        return 0;
    for (int i = 0; i < 64 && (__inbyte(0x64) & 1); ++i)
        (void)__inbyte(0x60);
    // First port disabled, AUX enabled, IRQ12 masked during setup.
    if (!WritePort(0x64, 0x60) || !WritePort(0x60, 0x54) || !WritePort(0x64, 0xa8) ||
        !ResetMouse() || !Command(0xf6) || !WritePort(0x64, 0x60) || !WritePort(0x60, 0x56) ||
        !Command(0xf4))
        return 0;
    __outbyte(0xa1, 0xef);
    __outbyte(0x21, 0xfb);
    return 1;
}

static unsigned NextByte(void)
{
    // Back-to-back IRQs can arrive before the CPU resumes after HLT.
    while (MouseTail == MouseHead)
        WaitForMouse();
    unsigned next = (MouseTail + 1) & 255;
    unsigned value = MouseQueue[next];
    MouseTail = next;
    return value;
}

MouseEvent ReadMouse(void)
{
    unsigned flags;
    do {
        flags = NextByte();
    } while (!(flags & 8));
    int x = (int)NextByte();
    int y = (int)NextByte();
    MouseEvent e;
    e.dx = (flags & 64) ? 0 : x - ((flags & 16) ? 256 : 0);
    e.dy = (flags & 128) ? 0 : ((flags & 32) ? 256 : 0) - y;
    e.left = flags & 1;
    e.right = (flags & 2) != 0;
    return e;
}

void StopMouse(void)
{
    __outbyte(0xa1, 0xff);
    __outbyte(0x21, 0xff);
    (void)Command(0xf5);
}

static Cursor bootCursor;

void ShowCursor(const Framebuffer *f, int x, int y, unsigned white)
{
    CursorShow(&bootCursor, f, x, y, 1, white);
}

void HideCursor(const Framebuffer *f)
{
    (void)f;
    CursorHide(&bootCursor);
}

// Shell owns the PS/2 controller. Keep PIT enabled and both input IRQs masked.
int PointerStart(void)
{
    PointerInput(0, 0);
    __outbyte(0xa1, 0xff);
    if (!WritePort(0x64, 0xad) || !WritePort(0x64, 0xa7))
        return 0;
    for (int i = 0; i < 256 && (__inbyte(0x64) & 1); i++)
        (void)__inbyte(0x60);
    return WritePort(0x64, 0x60) && WritePort(0x60, 0x54) && WritePort(0x64, 0xa8) &&
           ResetMouse() && Command(0xf6) && WritePort(0x64, 0x60) && WritePort(0x60, 0x44) &&
           WritePort(0x64, 0xae) && Command(0xf4);
}

void PointerStop(void)
{
    (void)Command(0xf5);
    (void)WritePort(0x64, 0xa7);
}

int PointerInput(MouseEvent *e, int *key)
{
    static unsigned char packet[3];
    static int n, mods;
    if (!e) {
        n = 0;
        mods &= DS_CAPS;
        return 0;
    }
    for (;;) {
        unsigned char st = __inbyte(0x64);
        if (!(st & 1)) {
            SmpIdle(1);
            SoundPoll();
            if (key && GpuAnimate()) {
                SmpIdle(0);
                return 5;
            }
            if (key && (FtpUiBusy() || VideoPending() || VideoWake())) {
                SmpIdle(0);
                return 4;
            }
            if (key && SmpSample()) {
                SmpIdle(0);
                return 3;
            }
            _mm_pause();
            continue;
        }
        SmpIdle(0);
        unsigned char b = __inbyte(0x60);
        if (st & 0xc0) {
            n = 0;
            if (!(st & 0x20))
                mods &= DS_CAPS;
            continue;
        }
        if (!(st & 0x20)) {
            int code = DesktopScan(b, &mods);
            if ((code & 255) == 1) {
                n = 0;
                return 0;
            }
            if (key && code) {
                *key = code;
                return 2;
            }
            continue;
        }
        if (!n && !(b & 8))
            continue;
        packet[n++] = b;
        if (n == 3) {
            n = 0;
            int flags = packet[0];
            e->dx = (flags & 64) ? 0 : packet[1] - ((flags & 16) ? 256 : 0);
            e->dy = (flags & 128) ? 0 : ((flags & 32) ? 256 : 0) - packet[2];
            e->left = flags & 1;
            e->right = (flags & 2) != 0;
            return 1;
        }
    }
}

int PointerRead(MouseEvent *e)
{
    return PointerInput(e, 0);
}
