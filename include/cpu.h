#ifndef CPU_H
#define CPU_H

void LoadGdt(void);
void InitializeIdt(void);
void LoadTaskRegister(void);
int VerifyBreakpointHandler(void);
int VerifyTimerIrq(void);
void StartPeriodicTimer(void);
void StopPeriodicTimer(void);
unsigned long long ReadTimerSeconds(void);
void WaitForNextTimerTick(void);
__declspec(noreturn) void HaltCpu(void);
__declspec(noreturn) void KernelTrap(unsigned int vector);

void EnableCpuInterrupts(void);
void DisableCpuInterrupts(void);

#endif
