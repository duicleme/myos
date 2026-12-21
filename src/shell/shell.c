#include "user_program.h"
#include "shell.h"
#include "system_commands.h"
#include "desktop.h"
#include "editor_host.h"
#include "wm.h"
#include "font.h"
#include "graphics.h"
#include "cursor.h"
#include "desktop_char.h"
#include "task.h"
#include "syscall.h"
#include "cpu.h"
#include "sound.h"
#include "tcpip.h"
#include "ftp.h"
#include "fat32.h"
#include "myos_text.h"
#include <intrin.h>

static LogLine report;
static int shellRan;

static const char *const desktopHelp[] = {
    "25 MOUSETEST / 26 WMTEST / 27 UITEST",
    "28 FILES / EXPLORER   29 EDITOR",
    "29-1 TERMINAL / TERM",
    "X - FILES EDITOR TERMINAL",
    "MP4 /HD352.MP4 / VDECON VDECOFF VDECSTAT",
    "GPUHELP GPUBENCH BLTPROF",
    "BLTON BLTOFF BLTSTAT",
    "EDINSTALL / RUN EDITOR.ELF",
};
static const char *const commandHelp[] = {
    "NETTEST NETINFO IPHELP IPTEST MEM VER",
    "DHCP LANTEST NSLOOKUP TCPTEST HTTPGET HTTPSGET",
    "33-1 SOUNDINFO SOUNDOUT SOUNDPIN SOUNDTEST PLAY VOLUME",
    "SOUNDDIAG SOUNDTRACE",
    "FTP FTPHELP FTPLOGIN FTPLS FTPGET FTPPUT",
    "TASKTEST TASKLIST TASKSTOP TASKINFO",
    "PS THREADS PROCINFO THREADTEST",
    "SYSINFO SYSTEST USERTEST",
    "ELFTEST ELFSAVE RUN DUSK.ELF",
    "MATRIX / MATRIX 16 - ESC TO RETURN",
    "UP ARROW RECALLS LAST COMMAND",
};

static void ShowHelp(int full)
{
    if (!full) {
        report(SHELL_BANNER);
        report("HELP FOR COMMANDS - ESC OR EXIT TO LEAVE");
        report("18 MULTITASKING READY - TASKTEST");
        report("20 SYSTEST / 21 USERTEST");
        report("22 ELFTEST / ELFSAVE / RUN DUSK.ELF");
    }
    report(full ? "GFXTEST / FONTTEST / TESTFONT2" : "23 GFXTEST / 24 FONTTEST / TESTFONT2");
    for (unsigned i = 0; i < sizeof desktopHelp / sizeof desktopHelp[0]; i++)
        report(desktopHelp[i]);
    if (full)
        for (unsigned i = 0; i < sizeof commandHelp / sizeof commandHelp[0]; i++)
            report(commandHelp[i]);
}

static void FtpShellPassword(void)
{
    char pass[128];
    unsigned n = 0;
    int shift = 0, ext = 0, caps = 0, enterDown = 1;
    for (;;) {
        unsigned k = ConsoleScan();
        if (k == 0xe0) {
            ext = 1;
            continue;
        }
        if (ext) {
            ext = 0;
            continue;
        }
        if (k == 42 || k == 54) {
            shift = 1;
            continue;
        }
        if (k == 170 || k == 182) {
            shift = 0;
            continue;
        }
        if (k == 0x9c) {
            enterDown = 0;
            continue;
        }
        if (k & 128)
            continue;
        if (k == 58) {
            caps = !caps;
            continue;
        }
        if (k == 1) {
            FtpCancelPassword();
            report("FTP login canceled");
            break;
        }
        if (k == 28) {
            if (enterDown)
                continue;
            pass[n] = 0;
            FtpPassword(pass, report);
            break;
        }
        if (k == 14) {
            if (n)
                n--;
            continue;
        }
        char c = DesktopChar((int)k | (shift ? 256 : 0) | (caps ? 1024 : 0));
        if (c && n < 127)
            pass[n++] = c;
    }
    volatile char *p = pass;
    for (unsigned j = 0; j < sizeof pass; j++)
        p[j] = 0;
}

static int FtpShellCommand(const char *line)
{
    int r = FtpCommand(line, report);
    if (r == 2)
        FtpShellPassword();
    return r != 0;
}

static int FtpArguments(const char *line, unsigned n)
{
    if (n < 4 || line[0] != 'F' || line[1] != 'T' || line[2] != 'P')
        return 0;
    for (unsigned i = 3; i < n; i++)
        if (line[i] == ' ')
            return 1;
    return 0;
}

typedef struct {
    const char *name, *alias;
    int (*open)(void);
    const char *success, *failure;
} DesktopCommand;

static const DesktopCommand launchers[] = {
    {"X", 0, StartDesktop, "MYOS DESKTOP EXIT", "FAIL DESKTOP - CHECK MEMORY / MOUSE"},
    {"TERM", "TERMINAL", TerminalTest, "29-1 TERMINAL EXIT", "FAIL TERMINAL"},
    {"FTP", 0, FtpTest, "FTP EXIT", "FAIL FTP desktop"},
    {"EDITOR", 0, EditorTest, "29 EDITOR EXIT", "FAIL EDITOR"},
    {"FILES", "EXPLORER", FilesTest, "28 FILES EXIT", "FAIL FILES"},
    {"WMTEST", "UITEST", WmTest, "27 UI EXIT", "FAIL WM - CHECK RAM DISPLAY OR PS2"},
    {"MOUSETEST", 0, MouseTest, "25 CURSOR TEST EXIT", "FAIL PS2 MOUSE"}};

static int LaunchDesktopCommand(const char *line)
{
    for (unsigned i = 0; i < sizeof launchers / sizeof launchers[0]; i++) {
        const DesktopCommand *app = &launchers[i];
        if (!TextEqual(line, app->name) && (!app->alias || !TextEqual(line, app->alias)))
            continue;
        int ok = app->open();
        if (app->open != FtpTest)
            report(SHELL_BANNER);
        report(ok ? app->success : app->failure);
        return 1;
    }
    return 0;
}

static void RunElf(const char *path)
{
    if (!TextEqual(path, "EDITOR.ELF") && !TextEqual(path, "/EDITOR.ELF")) {
        ElfCommand(path, report);
        return;
    }
    if (!PrepareEditorElf(path, report))
        return;
    int ok = EditorTest();
    EndEditorElf();
    report(SHELL_BANNER);
    report(ok ? "EDITOR.ELF EXIT" : "FAIL DESKTOP");
}

// Only the final FAT parser may split the line in place. Preserve argument case.
static void Execute(char *line)
{
    if (!*line)
        return;
    if (TextEqual(line, "CLS")) {
        report(SHELL_BANNER);
        return;
    }
    if (BootSystemCommand(line, report) || LaunchDesktopCommand(line))
        return;
    if (TextEqual(line, "THREADTEST")) {
        ThreadTest(report);
        return;
    }
    if (TextEqual(line, "MATRIX") || TextEqual(line, "MATRIX 16")) {
        MatrixRun(TextEqual(line, "MATRIX 16") ? 16u : 8u, ConsoleScan, report);
        return;
    }
    if (FtpShellCommand(line) || SoundCommand(line, report) || IpCommand(line, report))
        return;
    if (TextEqual(line, "EDINSTALL"))
        InstallEditorElf(report);
    else if (TextEqual(line, "ELFTEST"))
        ElfCommand(0, report);
    else if (TextEqual(line, "ELFSAVE"))
        ElfCommand("", report);
    else if (TextStartsWith(line, "RUN ") && line[4])
        RunElf(line + 4);
    else if (TextEqual(line, "USERTEST"))
        UserTest(report);
    else if (TextEqual(line, "SYSTEST"))
        SysTest(report);
    else if (TextEqual(line, "NETTEST"))
        NetworkTest(report);
    else if (TextEqual(line, "TESTFONT2")) {
        TestFont2(ConsoleScan);
        report(SHELL_BANNER);
    } else if (TextEqual(line, "FONTTEST")) {
        FontDemo(ConsoleScan);
        report(SHELL_BANNER);
    } else if (TextEqual(line, "GFXTEST")) {
        GfxDemo(ConsoleScan);
        report(SHELL_BANNER);
    } else {
        if (TextEqual(line, "HELP"))
            ShowHelp(1);
        FatShellCommand(line, report);
    }
}

static void DrawPrompt(const char *line, unsigned length)
{
    enum { VISIBLE = 78 };

    char prompt[8 + VISIBLE + 2] = "SHELL > ";
    unsigned shown = length > VISIBLE ? VISIBLE : length;
    for (unsigned i = 0; i < shown; i++)
        prompt[8 + i] = line[length - shown + i];
    prompt[8 + shown] = '_';
    prompt[9 + shown] = 0;
    report(prompt);
}

static char DecodeKey(unsigned key, int shift, int caps, int ftpArgument)
{
    static const char keys[] = "??1234567890-?\b?QWERTYUIOP??\r?ASDFGHJKL?????ZXCVBNM?.???? ";
    if (ftpArgument)
        return DesktopChar((int)key | (shift ? 256 : 0) | (caps ? 1024 : 0));
    if (key == 0x28)
        return '"';
    if (key == 0x35)
        return '/';
    return key < sizeof keys - 1 && keys[key] != '?' ? keys[key] : 0;
}

static void RunShell(void)
{
    static char line[SHELL_LINE_LIMIT + 1], history[SHELL_LINE_LIMIT + 1];
    unsigned length = 0, saved = 0;
    int shift = 0, caps = 0, extended = 0;
    if (!ConsoleBeginInput(report))
        return;
    StartPeriodicTimer();
    EnableCpuInterrupts();
    __outbyte(0x21, 0xfe);
    ShowHelp(0);
    DrawPrompt(line, 0);
    for (;;) {
        unsigned key = ConsoleScan();
        if (key == 0xe0) {
            extended = 1;
            continue;
        }
        if (extended) {
            extended = 0;
            if (key == 0x48) {
                length = saved;
                for (unsigned i = 0; i < saved; i++)
                    line[i] = history[i];
            } else if (key == 0x50)
                length = 0;
            else
                continue;
        } else if (key == 42 || key == 54) {
            shift = 1;
            continue;
        } else if (key == 170 || key == 182) {
            shift = 0;
            continue;
        } else if (key & 128)
            continue;
        else if (key == 58) {
            caps = !caps;
            continue;
        } else if (key == 1)
            break;
        else if (key == 0x1c) {
            line[length] = 0;
            if (TextEqual(line, "EXIT"))
                break;
            saved = length;
            for (unsigned i = 0; i < length; i++)
                history[i] = line[i];
            Execute(line);
            length = 0;
            if (!ConsoleBeginInput(report)) {
                TaskStop();
                return;
            }
            __outbyte(0x21, 0xfe);
            EnableCpuInterrupts();
        } else if (key == 0x0e) {
            if (!length)
                continue;
            length--;
        } else {
            if (length == SHELL_LINE_LIMIT)
                continue;
            char c = DecodeKey(key, shift, caps, FtpArguments(line, length));
            if (!c)
                continue;
            line[length++] = c;
        }
        // Key releases and modifier-only events leave the framebuffer untouched.
        DrawPrompt(line, length);
    }
    TaskStop();
    ConsoleEndInput();
}

void RunBootShellOnce(LogLine log)
{
    if (shellRan)
        return;
    shellRan = 1;
    report = log;
    report("30 NETWORK DRIVER LOOPBACK TEST");
    NetworkTest(report);
    report("31 DHCP AUTO CONFIGURATION");
    IpCommand("DHCP", report);
    report("PRESS ENTER FOR SHELL");
    if (ConsoleBeginInput(report)) {
        while (ConsoleScan() != 0x1c) {
        }
        ConsoleEndInput();
    }
    RunShell();
}
