#pragma once
#include "kernel.h"

// Startup modes are independent of the window slots in desktop.c.
typedef enum {
    DESKTOP_DEMOS = 0,
    DESKTOP_FILES,
    DESKTOP_EDITOR,
    DESKTOP_TERMINAL,
    DESKTOP_X,
    DESKTOP_FTP,
    DESKTOP_VIDEO = 7
} DesktopMode;

int RunDesktop(const Framebuffer *screen, DesktopMode mode);
int StartDesktop(void);
int FtpTest(void);
int TerminalTest(void);
int EditorTest(void);
int FilesTest(void);
