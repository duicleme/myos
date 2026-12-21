#include "system_commands.h"
#include "shell.h"
#include "terminal.h"
#include "task.h"
#include "syscall.h"
#include "network.h"
#include "kernel_heap.h"
#include "physical_memory.h"
#include "myos_text.h"

static const struct {
    const char *name;
    void (*run)(LogLine);
} statusCommands[] = {{"PS", ProcessInfo},   {"PROCINFO", ProcessInfo}, {"THREADS", ThreadList},
                      {"SYSINFO", SysInfo},  {"NETINFO", NetworkInfo},  {"TASKLIST", TaskStatus},
                      {"TASKINFO", TaskInfo}};

static void LogDecimal(const char *title, unsigned long long n, LogLine log)
{
    char buf[64], digits[24];
    unsigned k = 0, p = 0;
    while (*title && k < sizeof(buf) - sizeof(digits))
        buf[k++] = *title++;
    do {
        digits[p++] = (char)('0' + n % 10);
        n /= 10;
    } while (n);
    while (p)
        buf[k++] = digits[--p];
    buf[k] = 0;
    log(buf);
}

static int RunSystemCommand(const char *cmd, LogLine log, int graphical)
{
    for (unsigned i = 0; i < sizeof statusCommands / sizeof statusCommands[0]; ++i) {
        if (TextEqual(cmd, statusCommands[i].name)) {
            statusCommands[i].run(log);
            return 1;
        }
    }
    if (TextEqual(cmd, "MEM")) {
        if (graphical) {
            LogDecimal("Free physical pages   ", FreePhysicalPageCount(), log);
            LogDecimal("Free heap bytes       ", HeapFreeBytes(), log);
        } else {
            LogHex(log, "FREE PHYSICAL PAGES ", FreePhysicalPageCount());
            LogHex(log, "FREE HEAP BYTES ", HeapFreeBytes());
        }
    } else if (TextEqual(cmd, "VER")) {
        log(graphical ? MYOS_VERSION " / FAT32 Shell 1.6.0" : MYOS_VERSION " / FAT32 SHELL 1.6.0");
    } else if (TextEqual(cmd, "TASKTEST")) {
        TaskStart();
        log(graphical ? "Tasks started" : "TASK A B STARTED - USE TASKLIST");
    } else if (TextEqual(cmd, "TASKSTOP")) {
        TaskStop();
        log(graphical ? "Tasks stopped" : "TASKS STOPPED");
    } else
        return 0;
    return 1;
}

int BootSystemCommand(const char *cmd, LogLine log)
{
    return RunSystemCommand(cmd, log, 0);
}

int TerminalSystem(const char *cmd, LogLine log)
{
    return RunSystemCommand(cmd, log, 1);
}
