#ifndef MYOS_SYSCALL_H
#define MYOS_SYSCALL_H
typedef unsigned long long SysWord;

enum { SYS_VERSION = 0, SYS_TICKS = 1, SYS_GETPID = 2, SYS_GETTID = 3, SYS_ADD = 4 };

#define SYS_ENOSYS (~0ULL)
SysWord InvokeSysCall(SysWord number, SysWord a, SysWord b);
SysWord SysDispatch(SysWord number, SysWord a, SysWord b);
void SysInfo(void (*log)(const char *));
void SysTest(void (*log)(const char *));
#endif
