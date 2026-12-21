#include "keyboard.h"
#include <intrin.h>

// i8042 first port, scan set 2 with controller translation to set 1.
// Called with IF clear after the timer test. IRQ1 is the only enabled IRQ.
volatile unsigned char KeyboardByte;
void WaitForKeyboard(void);

static int Send(unsigned short port, unsigned char data)
{
    for (unsigned i = 0; i < 200000; ++i) {
        if (!(__inbyte(0x64) & 2)) {
            __outbyte(port, data);
            return 1;
        }
        _mm_pause();
    }
    return 0;
}

static int Receive(void)
{
    for (unsigned i = 0; i < 500000; ++i) {
        unsigned char status = __inbyte(0x64);
        if (status & 1) {
            int value = __inbyte(0x60);
            if (!(status & 0xe0))
                return value;
        }
        _mm_pause();
    }
    return -1;
}

static int KeyboardCommand(unsigned char command)
{
    for (int retry = 0; retry < 3; ++retry) {
        if (!Send(0x60, command))
            return 0;
        int reply = Receive();
        if (reply == 0xfa)
            return 1;
        if (reply != 0xfe)
            break;
    }
    return 0;
}

static int Configure(unsigned char value)
{
    return Send(0x64, 0x60) && Send(0x60, value);
}

int InitializeKeyboard(void)
{
    if (!Send(0x64, 0xad) || !Send(0x64, 0xa7))
        return 0;
    for (int i = 0; i < 64 && (__inbyte(0x64) & 1); ++i)
        (void)__inbyte(0x60);
    if (!Send(0x64, 0x20))
        return 0;
    int config = Receive();
    if (config < 0)
        return 0;
    // Keep mouse disabled. Poll for command acknowledgements before IRQ1.
    unsigned char mode = (unsigned char)((config & 0x04) | 0x60);
    if (!Configure(mode) || !Send(0x64, 0xae) || !KeyboardCommand(0xf5) || !KeyboardCommand(0xf0) ||
        !KeyboardCommand(2) || !KeyboardCommand(0xf4) || !Configure((unsigned char)(mode | 1)))
        return 0;
    __outbyte(0x21, 0xfd);
    return 1;
}

char ReadKeyboardChar(void)
{
    static const char keys[] = "??1234567890??\b?QWERTYUIOP??\r?ASDFGHJKL?????ZXCVBNM?????? ";
    int extended = 0;
    int skip = 0;
    for (;;) {
        KeyboardByte = 0;
        WaitForKeyboard();
        unsigned code = KeyboardByte;
        if (!code)
            continue;
        if (skip) {
            --skip;
            continue;
        }
        if (code == 0xe1) {
            skip = 5;
            continue;
        }
        if (code == 0xe0) {
            extended = 1;
            continue;
        }
        if (extended) {
            extended = 0;
            if (code == 0x1c)
                return '\r';
            continue;
        }
        if (code < sizeof(keys) - 1 && keys[code] != '?')
            return keys[code];
    }
}

void StopKeyboard(void)
{
    __outbyte(0x21, 0xff);
}
