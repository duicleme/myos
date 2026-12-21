#pragma once
#include "myos_log.h"
#define SHELL_BANNER "17 SHELL 1.6.0"
#define MYOS_VERSION "MyOS 35-15"
#define SHELL_LINE_LIMIT 2070

// Called with a live NVMe queue, or from the kernel fallback without a disk.
void RunBootShellOnce(LogLine log);
int ConsoleBeginInput(LogLine log);
void ConsoleEndInput(void);
unsigned char ConsoleScan(void);
