#pragma once
#include "myos_log.h"

void UserTest(LogLine log);
void ElfCommand(const char *path, LogLine log);

// cpu.asm transfers the optional third argument from R8 into user-mode RDX.
unsigned long long RunProbe(unsigned long long ip, unsigned long long sp,
                            unsigned long long argument);
