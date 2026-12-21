#pragma once

static char DesktopChar(int key)
{
    static const char lower[] =
        "\0\0"
        "1234567890-=\0\0qwertyuiop[]\0\000asdfghjkl;'\x60\0\\zxcvbnm,./\0*\0 ";
    static const char upper[] = "\0\0"
                                "!@#$%^&*()_+\0\0QWERTYUIOP{}\0\0ASDFGHJKL:\"~\0|ZXCVBNM<>?\0*\0 ";
    int k = key & 255, shift = key & 256;

    if (k < 58 && lower[k] >= 'a' && lower[k] <= 'z' && (key & 1024))
        shift = !shift;
    return k < 58 ? (shift ? upper : lower)[k] : 0;
}
