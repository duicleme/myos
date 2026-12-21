#include "syscall.h"
#include "task.h"
extern volatile SysWord TimerTicks;
extern SysWord EditorFileGate(SysWord write);
extern SysWord PresentFrame(unsigned palette);
static volatile SysWord calls;

SysWord SysDispatch(SysWord number, SysWord a, SysWord b)
{
    ++calls;
    switch (number) {
        case SYS_VERSION:
            return 1;
        case SYS_TICKS:
            return TimerTicks;
        case SYS_GETPID:
            return TaskCurrentPid();
        case SYS_GETTID:
            return TaskCurrentTid();
        case 7:
            return EditorFileGate(a);
        case 6:
            return PresentFrame((unsigned)b);
        case SYS_ADD:
            return a + b;
        default:
            return SYS_ENOSYS;
    }
}

static void Hex(void (*log)(const char *), const char *label, SysWord value)
{
    char s[64];
    unsigned n = 0;
    while (label[n]) {
        s[n] = label[n];
        ++n;
    }
    for (unsigned i = 0; i < 16; ++i)
        s[n + i] = "0123456789ABCDEF"[(value >> (60 - 4 * i)) & 15];
    s[n + 16] = 0;
    log(s);
}

void SysInfo(void (*log)(const char *))
{
    log("20 SYSTEM CALL - INT 80H RING 0 AND 3");
    Hex(log, "ABI VERSION ", InvokeSysCall(SYS_VERSION, 0, 0));
    Hex(log, "PID ", InvokeSysCall(SYS_GETPID, 0, 0));
    Hex(log, "TID ", InvokeSysCall(SYS_GETTID, 0, 0));
    Hex(log, "TICKS ", InvokeSysCall(SYS_TICKS, 0, 0));
    Hex(log, "CALL COUNT ", calls);
}

static volatile SysWord pid[2], tid[2], result[2], elapsed[2];

static void Worker(unsigned i)
{
    SysWord start = InvokeSysCall(SYS_TICKS, 0, 0);
    pid[i] = InvokeSysCall(SYS_GETPID, 0, 0);
    tid[i] = InvokeSysCall(SYS_GETTID, 0, 0);
    result[i] = InvokeSysCall(SYS_ADD, 100, i);
    ThreadSleep(5);
    elapsed[i] = InvokeSysCall(SYS_TICKS, 0, 0) - start;
}

void SysTest(void (*log)(const char *))
{
    int ok = InvokeSysCall(SYS_VERSION, 0, 0) == 1 && InvokeSysCall(SYS_ADD, 20, 22) == 42;
    log(ok ? "OK SYSCALL ABI AND RETURN" : "FAIL SYSCALL ABI");
    log(InvokeSysCall(999, 0, 0) == SYS_ENOSYS ? "OK UNKNOWN CALL REJECTED" : "FAIL UNKNOWN CALL");
    log(InvokeSysCall(SYS_GETPID, 0, 0) == 1 && InvokeSysCall(SYS_GETTID, 0, 0) == 1
            ? "OK SHELL PID TID"
            : "FAIL SHELL PID TID");
    if (!ProcessBegin()) {
        log("STOP TASKTEST FIRST FOR THREAD TEST");
        return;
    }
    for (unsigned i = 0; i < 2; ++i)
        pid[i] = tid[i] = result[i] = elapsed[i] = 0;
    unsigned a = ThreadCreate(Worker, 0), b = ThreadCreate(Worker, 1);
    ThreadJoin(a);
    ThreadJoin(b);
    ok = a && b && pid[0] > 1 && pid[0] == pid[1] && tid[0] > 1 && tid[1] > 1 && tid[0] != tid[1] &&
         result[0] == 100 && result[1] == 101 && elapsed[0] >= 5 && elapsed[1] >= 5;
    TaskStop();
    log(ok ? "OK THREAD SYSCALL PID TID TICKS" : "FAIL THREAD SYSCALL");
}
