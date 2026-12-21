#include "user_program.h"
#include "fat32.h"
#include "cpu.h"
#include "boot_display.h"
#include <intrin.h>
#include "syscall.h"
#include "build/dusk.inc"
typedef SysWord U64;
typedef unsigned char Byte;
typedef void (*Log)(const char *);
extern volatile unsigned TaskActive;
extern volatile U64 TimerTicks;
#define BASE 0xffff808000000000ULL
#define FRAME 0x000ffffffffff000ULL
#define NX (1ULL << 63)
#include "elf_layout.h"
// The enlarged mailbox is below a guard and four stack pages.
static Byte pool[(PAGES + TABLE_PAGES + 1) * 4096];
static unsigned *pixels;
static unsigned frames;
static volatile unsigned running;
static U64 lastFrame;
#include "elf_loader.inc"

U64 PresentFrame(unsigned palette)
{
    if (!running)
        return SYS_ENOSYS;
    if (!frames)
        CanvasStart();
    CanvasShow(pixels, palette);
    frames++;
    // IRQ0 is enabled only while waiting inside the kernel.
    EnableCpuInterrupts();
    while (TimerTicks - lastFrame < 3)
        _mm_pause();
    DisableCpuInterrupts();
    lastFrame = TimerTicks;
    unsigned char st = __inbyte(0x64);
    if (st & 1) {
        unsigned char key = __inbyte(0x60);
        if (!(st & 0xe0))
            return key;
    }
    return 0;
}

void ElfCommand(const char *path, Log log)
{
    unsigned size = sizeof dusk;
    const Byte *file = dusk;
    if (TaskActive) {
        log("TASKSTOP FIRST");
        return;
    }
    if (path && !*path) {
        log(SaveElf(dusk, size) ? "SAVED DUSK.ELF" : "FAIL SAVE - CHECK MOUNT OR NAME");
        return;
    }
    if (path) {
        file = ReadElf(path, &size);
        if (!file) {
            log("FAIL ELF READ - CHECK MOUNT AND PATH");
            return;
        }
    }
    U64 *root = (U64 *)(((U64)pool + 4095) & ~4095ULL);
    U64 old = __readcr3(), *src = (U64 *)(old & FRAME), ip = 0;
    if ((src[257] & 1) || (__readcr4() & 4096)) {
        log("FAIL ELF ADDRESS SPACE");
        return;
    }
    SetupRoot(root, src);
    const char *error = Load(file, size, root, &ip, (__readmsr(0xc0000080) & 2048) ? NX : 0);
    if (error) {
        log(error);
        return;
    }
    pixels = (unsigned *)(root + TABLE_PAGES * 512 + 8192);
    frames = 0;
    lastFrame = TimerTicks;
    U64 flags = __readeflags();
    DisableCpuInterrupts();
    running = 1;
    __writecr3((U64)root);
    U64 code = RunProbe(ip, BASE + 4096 * PAGES - 40, BASE + 65536);
    __writecr3(old);
    running = 0;
    if (flags & 512)
        EnableCpuInterrupts();
    if (frames)
        log("17 SHELL 1.6.0");
    log(path ? "FAT32 ELF64 - RING 3" : "DUSK.ELF - EMBEDDED ELF64 - RING 3");
    log(code     ? "FAIL ELF EXIT OR USER FAULT"
        : frames ? "ELF PASS - FRAMES PRESENTED - EXIT 0"
                 : "ELF EXIT 0 - NO FRAMES");
}

#include "app/editor_ipc.h"
#include "editor_host.h"
#include "build/editor.inc"
#include <stddef.h>
static U64 *editorRoot, entry;
static EditorMail *mail;
static int active;
static volatile int inCall;
static char message[80];

static void messageCopy(char *out, const char *src)
{
    int i = 0;
    while (i < 79 && src[i]) {
        out[i] = src[i];
        i++;
    }
    out[i] = 0;
}

static int matchesEditor(const Byte *file, unsigned n)
{
    if (!file || n != sizeof editorElf)
        return 0;
    for (unsigned i = 0; i < n; i++)
        if (file[i] != editorElf[i])
            return 0;
    return 1;
}

void InstallEditorElf(EditorLog log)
{
    int exists = EditorFileStatus("/EDITOR.ELF");
    if (exists == 1) {
        unsigned n = 0;
        const Byte *p = ReadElf("/EDITOR.ELF", &n);
        log(matchesEditor(p, n) ? "EDITOR.ELF ALREADY INSTALLED" : "EXISTS - NOT OVERWRITTEN");
        return;
    }
    if (exists < 0) {
        log("CHECK MYOS FAT32 VOLUME");
        return;
    }
    log(InstallEditorFile(editorElf, sizeof editorElf) ? "SAVED /EDITOR.ELF - VERIFIED"
                                                       : "INSTALL FAILED");
}

int IsEditorElf(void)
{
    return active;
}

void EndEditorElf(void)
{
    active = 0;
    mail = 0;
}

int PrepareEditorElf(const char *path, EditorLog log)
{
    if (active || running || TaskActive) {
        log("CLOSE EDITOR OR TASKSTOP FIRST");
        return 0;
    }
    int status = EditorFileStatus(path);
    int relative = path[0] != '/';
    if (relative && status == 0) {
        path = "/EDITOR.ELF";
        status = EditorFileStatus(path);
    }
    const Byte *p = editorElf;
    unsigned n = sizeof editorElf;
    if (status == 1) {
        p = ReadElf(path, &n);
        if (!matchesEditor(p, n)) {
            log("FAIL EDITOR.ELF VERSION OR READ");
            log("OLD EDITOR: DEL /EDITOR.ELF THEN EDINSTALL");
            return 0;
        }
    } else if (!relative || status == -2) {
        log("FAIL EDITOR.ELF READ");
        return 0;
    }
    U64 *root = (U64 *)(((U64)pool + 4095) & ~4095ULL);
    U64 *src = (U64 *)(__readcr3() & FRAME);
    if ((src[257] & 1) || (__readcr4() & 4096)) {
        log("FAIL ELF ADDRESS SPACE");
        return 0;
    }
    SetupRoot(root, src);
    const char *err = Load(p, n, root, &entry, (__readmsr(0xc0000080) & 2048) ? NX : 0);
    if (err) {
        log(err);
        return 0;
    }
    editorRoot = root;
    mail = (EditorMail *)((Byte *)(root + TABLE_PAGES * 512) + ED_MAIL_RVA);
    active = 1;
    log(status == 1 ? "EDITOR.ELF / FAT32" : "EDITOR.ELF / EMBEDDED");
    return 1;
}

// This service is only enabled while the matching bundled editor is executing.
// Access the mailbox through its kernel mapping, never a user-supplied pointer.
U64 EditorFileGate(U64 write)
{
    if (!inCall || !mail || write > 1)
        return SYS_ENOSYS;
    Editor *s = &mail->state;
    mail->name[1023] = 0;
    const char *err;
    if (write) {
        if ((unsigned)s->n > ED_MAX || mail->previous < -1 || mail->previous > ED_MAX)
            return 1;
        err = EditorWrite(mail->name, s->original, mail->previous, s->data, s->n);
    } else
        err = EditorRead(mail->name, s->data, &s->n);
    if (err)
        messageCopy(mail->message, err);
    return err != 0;
}

// Only transfer the value fields. Menu entries and message pointers stay local.
int EditorInvoke(unsigned op, int a, int b)
{
    if (!active || !mail)
        return 0;
    EditorMail *m = mail;
    Byte *dst = (Byte *)&m->state, *src = (Byte *)&ed;
    unsigned bytes = (unsigned)offsetof(Editor, menu);
    unsigned begin = (unsigned)offsetof(Editor, path);
    for (unsigned i = begin; i < bytes; i++)
        dst[i] = src[i];
    m->state.buttons = ed.buttons;
    m->op = op;
    m->a = a;
    m->b = b;
    m->message[0] = 0;
    U64 flags = __readeflags();
    DisableCpuInterrupts();
    U64 old = __readcr3();
    inCall = 1;
    __writecr3((U64)editorRoot);
    U64 code = RunProbe(entry, BASE + 4096 * PAGES - 40, BASE + ED_MAIL_RVA);
    __writecr3(old);
    inCall = 0;
    if (flags & 512)
        EnableCpuInterrupts();
    if (code != ED_MAGIC) {
        EndEditorElf();
        ed.msg = "ELF fault - built-in recovery";
        return 1;
    }
    for (unsigned i = begin; i < bytes; i++)
        src[i] = dst[i];
    // The mailbox owns undo, clipboard and the original. The compositor reads the current text.
    if ((unsigned)ed.n <= ED_MAX)
        __movsb((Byte *)ed.data, (Byte *)m->state.data, (unsigned)ed.n + 1);
    ed.buttons = m->state.buttons;
    messageCopy(message, m->message);
    ed.msg = message[0] ? message : 0;
    return 1;
}
