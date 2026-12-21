// The boot shell and disk confirmation screen share the PS/2 polling path.
#include "shell.h"
#include "cpu.h"
#include "keyboard.h"
#include "smp.h"
#include <intrin.h>

/* Poll with IRQs disabled. A fresh make after release is required. */
int ConsoleBeginInput(LogLine report)
{
    DisableCpuInterrupts();
    if (!InitializeKeyboard()) {
        report("FAIL KEYBOARD - NO WRITE");
        return 0;
    }
    __outbyte(0x21, 0xff);
    for (unsigned i = 0; i < 256 && (__inbyte(0x64) & 1); i++)
        (void)__inbyte(0x60);
    return 1;
}

void ConsoleEndInput(void)
{
    StopKeyboard();
    StartPeriodicTimer();
    EnableCpuInterrupts();
}

unsigned char ConsoleScan(void)
{
    SmpIdle(1);
    for (;;) {
        unsigned char st = __inbyte(0x64);
        if (st & 1) {
            unsigned char k = __inbyte(0x60);
            if (!(st & 0xe0)) {
                SmpIdle(0);
                return k;
            }
        }
        _mm_pause();
    }
}
