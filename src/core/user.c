#include "user_program.h"
#include "cpu.h"
#include <intrin.h>
typedef unsigned long long Word;
extern unsigned char ProbeStart[], ProbeEnd[];

#define BASE 0xffff808000000000ULL
#define FRAME 0x000ffffffffff000ULL
// UEFI identity mapping. Six pages plus alignment padding.
static unsigned char storage[7 * 4096];

void UserTest(void (*log)(const char *))
{
    Word flags = __readeflags();
    DisableCpuInterrupts();
    Word original = __readcr3();
    volatile Word *old = (volatile Word *)(original & FRAME);
    volatile Word *root = (volatile Word *)(((Word)storage + 4095) & ~4095ULL);
    Word size = (Word)ProbeEnd - (Word)ProbeStart;
    const char *status = "USERTEST SKIP - ADDRESS SPACE";
    if (!(old[257] & 1) && !(__readcr4() & (1ULL << 12)) && size && size <= 4096) {
        for (unsigned i = 0; i < 512; i++)
            root[i] = old[i] & ~4ULL;
        for (unsigned i = 512; i < 3072; i++)
            root[i] = 0;
        root[257] = (Word)(root + 512) | 7;
        root[512] = (Word)(root + 1024) | 7;
        root[1024] = (Word)(root + 1536) | 7;
        root[1536] = (Word)(root + 2048) | 5;
        // One guard page below stack. Use NX if already enabled.
        root[1538] = (Word)(root + 2560) | 7 | ((__readmsr(0xc0000080) & 2048) ? 1ULL << 63 : 0);
        for (unsigned i = 0; i < size; i++)
            ((volatile unsigned char *)(root + 2048))[i] = ProbeStart[i];
        __writecr3((Word)root);
        Word result = RunProbe(BASE, BASE + 3 * 4096, 0);
        __writecr3(original);
        status = result == 0x30000002aULL ? "USERTEST PASS" : "USERTEST FAIL";
        if (result == 0x30000002aULL) {
            log("USER CS CPL 3 - INT 80H ADD 42");
            log("BACK TO KERNEL RING 0");
        }
    }
    if (flags & 512)
        EnableCpuInterrupts();
    log(status);
}
