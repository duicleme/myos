#include "cpu.h"

enum {
    PicMasterCommand = 0x20,
    PicMasterData = 0x21,
    PicSlaveCommand = 0xa0,
    PicSlaveData = 0xa1,
    PicMasterBase = 0x20,
    PicSlaveBase = 0x28,
    PitChannel0 = 0x40,
    PitCommand = 0x43,
    PitTicksPerSecond = 100,
    PitReload = (1193182 + PitTicksPerSecond / 2) / PitTicksPerSecond
};

#pragma pack(push, 1)

typedef struct {
    unsigned short limit;
    unsigned long long base;
} TableRegister;

typedef struct {
    unsigned short offsetLow;
    unsigned short selector;
    unsigned char ist, attributes;
    unsigned short offsetMiddle;
    unsigned int offsetHigh, reserved;
} IdtGate;

#pragma pack(pop)

typedef void (*InterruptEntry)(void);

extern const InterruptEntry ExceptionEntries[32];
void UnexpectedInterrupt(void);
void SyscallEntry(void);
void LoadIdt(const TableRegister *idtr);
void TestBreakpoint(void);
void WriteIoByte(unsigned short port, unsigned char value);
unsigned int WaitForTimerIrq(void);
void TimerIrqEntry(void);
void MouseIrqEntry(void);
void KeyboardIrqEntry(void);
void SpuriousMasterIrq(void);
void SpuriousSlaveIrq(void);

volatile unsigned int BreakpointSeen;
volatile unsigned long long TimerTicks;
static __declspec(align(16)) IdtGate Idt[256];

TableRegister ApIdtr;
void ApWake(void);
void ApSpurious(void);

void InitializeIdt(void)
{
    for (unsigned int vector = 0; vector < 256; ++vector) {
        InterruptEntry entry = vector < 32 ? ExceptionEntries[vector] : UnexpectedInterrupt;
        switch (vector) {
            case 241:
                entry = ApWake;
                break;
            case 255:
                entry = ApSpurious;
                break;
            case 0x80:
                entry = SyscallEntry;
                break;
            case PicMasterBase:
                entry = TimerIrqEntry;
                break;
            case PicMasterBase + 1:
                entry = KeyboardIrqEntry;
                break;
            case PicMasterBase + 7:
                entry = SpuriousMasterIrq;
                break;
            case PicSlaveBase + 4:
                entry = MouseIrqEntry;
                break;
            case PicSlaveBase + 7:
                entry = SpuriousSlaveIrq;
                break;
        }
        unsigned long long address = (unsigned long long)entry;
        Idt[vector].offsetLow = (unsigned short)address;
        Idt[vector].selector = 0x08;
        Idt[vector].ist = 0;
        Idt[vector].attributes = (vector == 0x80) ? 0xee : 0x8e;
        Idt[vector].offsetMiddle = (unsigned short)(address >> 16);
        Idt[vector].offsetHigh = (unsigned int)(address >> 32);
        Idt[vector].reserved = 0;
    }

    TableRegister idtr;
    idtr.limit = sizeof(Idt) - 1;
    idtr.base = (unsigned long long)Idt;
    ApIdtr = idtr;
    LoadIdt(&idtr);
}

int VerifyBreakpointHandler(void)
{
    BreakpointSeen = 0;
    TestBreakpoint();
    return BreakpointSeen == 1;
}

static void WritePic(unsigned short port, unsigned char value)
{
    WriteIoByte(port, value);
    WriteIoByte(0x80, 0); /* Legacy I/O delay between PIC initialization writes. */
}

int VerifyTimerIrq(void)
{
    TimerTicks = 0;

    /* Mode 0 drives OUT low until the one-shot count expires. */
    WriteIoByte(PitCommand, 0x30);
    WritePic(PicMasterData, 0xff);
    WritePic(PicSlaveData, 0xff);
    WritePic(PicMasterCommand, 0x11);
    WritePic(PicSlaveCommand, 0x11);
    WritePic(PicMasterData, PicMasterBase);
    WritePic(PicSlaveData, PicSlaveBase);
    WritePic(PicMasterData, 0x04); /* Slave connected to master IRQ2. */
    WritePic(PicSlaveData, 0x02);
    WritePic(PicMasterData, 0x01); /* 8086 mode with explicit EOI. */
    WritePic(PicSlaveData, 0x01);
    WritePic(PicSlaveData, 0xff);
    WritePic(PicMasterData, 0xfe); /* Unmask only IRQ0. */

    WriteIoByte(PitChannel0, (unsigned char)(PitReload & 0xff));
    WriteIoByte(PitChannel0, (unsigned char)(PitReload >> 8));
    unsigned int received = WaitForTimerIrq();
    WritePic(PicMasterData, 0xff);
    return received != 0;
}

void StartPeriodicTimer(void)
{
    /* Interrupts stay disabled until the first wait in the render loop. */
    TimerTicks = 0;
    WriteIoByte(PitCommand, 0x34); /* Channel 0, low/high bytes, mode 2. */
    WriteIoByte(PitChannel0, (unsigned char)(PitReload & 0xff));
    WriteIoByte(PitChannel0, (unsigned char)(PitReload >> 8));
    WritePic(PicMasterData, 0xfe);
}

void StopPeriodicTimer(void)
{
    /* The wait routine returns with CPU interrupts disabled. */
    WritePic(PicMasterData, 0xff);
}

unsigned long long ReadTimerSeconds(void)
{
    return TimerTicks / PitTicksPerSecond;
}
