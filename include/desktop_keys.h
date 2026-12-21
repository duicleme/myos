#pragma once

// PS/2 translated scan set 1. The state includes real modifier latches,
// the E0 prefix and the remaining bytes of the six-byte E1 Pause sequence.
// In particular E0 2A / E0 AA are keyboard-generated fake Shift codes
// (often wrapped around navigation keys with Num Lock on), NOT modifiers.
enum {
    DS_LSHIFT = 1,
    DS_RSHIFT = 2,
    DS_LCTRL = 4,
    DS_CAPSDOWN = 8,
    DS_CAPS = 16,
    DS_RCTRL = 32,
    DS_EXTENDED = 64,
    DS_PAUSE_UNIT = 128,
    DS_PAUSE_MASK = 7 * 128
};

static int DesktopScan(unsigned char b, int *mods)
{
    if (!b || b == 0xff) {
        *mods &= DS_CAPS;
        return 0;
    } // controller overrun/error
    if (*mods & DS_PAUSE_MASK) {
        *mods -= DS_PAUSE_UNIT;
        return 0;
    }
    if (b == 0xe1) {
        *mods = (*mods & ~DS_EXTENDED) | 5 * DS_PAUSE_UNIT;
        return 0;
    }
    if (b == 0xe0) {
        *mods |= DS_EXTENDED;
        return 0;
    }
    int extended = (*mods & DS_EXTENDED) != 0, sc = b & 127, release = (b & 128) != 0;
    *mods &= ~DS_EXTENDED;
    if (extended) {
        // No E0 Shift may change either real Shift latch. Filter the full
        // Print Screen sequence too, and recognize right Ctrl independently.
        if (sc == 29) {
            if (release)
                *mods &= ~DS_RCTRL;
            else
                *mods |= DS_RCTRL;
            return 0;
        }
        // E0 Enter, keypad slash, and the dedicated navigation block.
        if (sc != 28 && sc != 53 && sc != 71 && sc != 72 && sc != 73 && sc != 75 && sc != 77 &&
            sc != 79 && sc != 80 && sc != 81 && sc != 82 && sc != 83)
            return 0;
    } else {
        if (sc == 58) {
            if (release) {
                *mods &= ~DS_CAPSDOWN;
                return 0;
            }
            if (*mods & DS_CAPSDOWN)
                return 0;
            *mods = (*mods | DS_CAPSDOWN) ^ DS_CAPS;
        }
        if (sc == 42 || sc == 54 || sc == 29) {
            int bit = sc == 29 ? DS_LCTRL : sc == 42 ? DS_LSHIFT : DS_RSHIFT;
            if (release)
                *mods &= ~bit;
            else
                *mods |= bit;
            return 0;
        }
    }
    if (release)
        return 0;
    return sc | ((*mods & (DS_LSHIFT | DS_RSHIFT)) ? 256 : 0) |
           ((*mods & (DS_LCTRL | DS_RCTRL)) ? 512 : 0) | ((*mods & DS_CAPS) ? 1024 : 0);
}
