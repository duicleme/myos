#pragma once
#include "wm.h"
int TerminalDamage(WmEvent e, int down);

enum {
    TERM_UNCHANGED = -1,
    TERM_FILES = 1,
    TERM_EDITOR,
    TERM_EXIT,
    TERM_REFRESH,
    TERM_RESET,
    TERM_ELF,
    TERM_DESKTOP,
    TERM_FTP
};

int TerminalLaunchElf(int busy);
void TerminalStart(void);
void TerminalPaint(Window *w, const Framebuffer *f);
int TerminalEvent(Window *w, WmEvent e, int down);
const char *TerminalPath(void);
int TerminalSystem(const char *cmd, void (*log)(const char *));

int TerminalSecret(void);
void TerminalCancelSecret(void);
