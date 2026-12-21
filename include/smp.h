#pragma once
typedef void (*CoreJob)(unsigned);
void SmpFirmware(void *rsdp, unsigned long long low);
void SmpInit(void);
unsigned SmpCount(void);
unsigned SmpSubmit(CoreJob job);
int SmpDone(unsigned token);
void SmpIdle(int enter);
void SmpNap(unsigned core);
int SmpSample(void);
unsigned SmpUsage(unsigned core);
int SmpCommand(const char *cmd, void (*log)(const char *));
