#include "myos_log.h"
#include "task.h"
#include "cpu.h"
typedef unsigned long long U64;
extern volatile U64 TimerTicks;
void TaskSaveFx(void *p);
void TaskIdleWait(void);
#define MAX_THREADS 18u
#define STACK_SIZE 32768u
#define READY 1u
#define SLEEPING 2u
#define DEAD 3u

typedef struct {
    unsigned pid, tid;
    volatile unsigned state;
    void *frame;
    void (*entry)(unsigned);
    unsigned arg;
    U64 wake;
} TCB;

typedef struct {
    unsigned pid, threads;
} PCB;

static PCB process[2] = {{1, 1}, {0, 0}};
static __declspec(align(16)) unsigned char stacks[MAX_THREADS - 1][STACK_SIZE];
static TCB threads[MAX_THREADS];
static volatile unsigned current;
volatile unsigned TaskActive;
static volatile U64 counts[2], switches;
static unsigned nextTid = 2, nextPid = 2;

static void Bootstrap(void)
{
    unsigned i = current;
    threads[i].entry(threads[i].arg);
    DisableCpuInterrupts();
    threads[i].state = DEAD;
    EnableCpuInterrupts();
    for (;;)
        TaskIdleWait();
}

// Match cpu.asm TimerRestore: 15 saved registers and the five IRETQ words.
// Below them sit the 512-byte FXSAVE image and the saved stack pointer.
// Reserve Win64 shadow space and a synthetic return slot above the frame.
static void *MakeFrame(unsigned i)
{
    U64 top = (U64)(stacks[i - 1] + STACK_SIZE) - 40;
    U64 *r = (U64 *)(top - 160);
    unsigned char *fx = (unsigned char *)(((U64)r - 528) & ~15ULL);
    for (unsigned j = 0; j < 20; j++)
        r[j] = 0;
    r[15] = (U64)Bootstrap; // RIP
    r[16] = 8;              // CS
    r[17] = 0x202;          // RFLAGS with interrupts enabled
    r[18] = top;            // RSP
    r[19] = 0x10;           // SS
    TaskSaveFx(fx);
    *(U64 *)(fx + 512) = (U64)r;
    return fx;
}

void ThreadSleep(unsigned ticks)
{
    DisableCpuInterrupts();
    threads[current].wake = TimerTicks + ticks;
    threads[current].state = SLEEPING;
    EnableCpuInterrupts();
    while (threads[current].state == SLEEPING)
        TaskIdleWait();
}

int ProcessBegin(void)
{
    if (TaskActive)
        return 0;
    DisableCpuInterrupts();
    current = 0;
    threads[0].pid = 1;
    threads[0].tid = 1;
    threads[0].state = READY;
    process[1].pid = nextPid++;
    process[1].threads = 0;
    switches = 0;
    TaskActive = 1;
    EnableCpuInterrupts();
    return 1;
}

unsigned ThreadCreate(void (*entry)(unsigned), unsigned arg)
{
    unsigned id = 0;
    DisableCpuInterrupts();
    if (TaskActive && current == 0)
        for (unsigned i = 1; i < MAX_THREADS; i++)
            if (!threads[i].state) {
                threads[i].pid = process[1].pid;
                threads[i].tid = nextTid++;
                threads[i].entry = entry;
                threads[i].arg = arg;
                threads[i].frame = MakeFrame(i);
                threads[i].state = READY;
                process[1].threads++;
                id = i;
                break;
            }
    EnableCpuInterrupts();
    return id;
}

void ThreadJoin(unsigned i)
{
    if (i && i < MAX_THREADS)
        while (threads[i].state != DEAD && threads[i].state != 0)
            TaskIdleWait();
}

void TaskStop(void)
{
    DisableCpuInterrupts();
    TaskActive = 0;
    for (unsigned i = 1; i < MAX_THREADS; i++)
        threads[i].state = 0;
    process[1].pid = 0;
    process[1].threads = 0;
    EnableCpuInterrupts();
}

void *TaskSchedule(void *frame)
{
    unsigned next = current;
    if (!TaskActive)
        return frame;
    threads[current].frame = frame;
    for (unsigned i = 0; i < MAX_THREADS; i++) {
        next = (next + 1) % MAX_THREADS;
        if (threads[next].state == SLEEPING && threads[next].wake <= TimerTicks)
            threads[next].state = READY;
        if (threads[next].state == READY)
            break;
    }
    if (next != current) {
        current = next;
        ++switches;
    }
    return threads[current].frame;
}

static void WorkerA(unsigned arg)
{
    (void)arg;
    for (;;)
        ++counts[0];
}

static void WorkerB(unsigned arg)
{
    (void)arg;
    for (;;) {
        ++counts[1];
        ThreadSleep(10);
    }
}

void TaskStart(void)
{
    if (ProcessBegin()) {
        counts[0] = counts[1] = 0;
        ThreadCreate(WorkerA, 0);
        ThreadCreate(WorkerB, 0);
    }
}

void TaskStatus(TaskLog log)
{
    LogHex(log, "TASK A HEX ", counts[0]);
    LogHex(log, "TASK B HEX ", counts[1]);
    LogHex(log, "SWITCH HEX ", switches);
    log(TaskActive ? "TASKS ACTIVE" : "TASKS STOPPED");
}

void TaskInfo(TaskLog log)
{
    log("18 MULTITASKING - RING 0");
    log("PIT 100 HZ ROUND ROBIN");
    TaskStatus(log);
}

void ProcessInfo(TaskLog log)
{
    log("PID 1 KERNEL SHELL");
    if (process[1].pid) {
        LogHex(log, "WORKER PID HEX ", process[1].pid);
        LogHex(log, "THREAD COUNT HEX ", process[1].threads);
    }
    log("SHARED KERNEL ADDRESS SPACE");
}

void ThreadList(TaskLog log)
{
    log("TID 1 SHELL RUNNING");
    for (unsigned i = 1; i < MAX_THREADS; i++)
        if (threads[i].state) {
            LogHex(log,
                   threads[i].state == DEAD       ? "EXIT TID "
                   : threads[i].state == SLEEPING ? "SLEEP TID "
                                                  : "READY TID ",
                   threads[i].tid);
        }
}

void MutexLock(volatile unsigned *m)
{
    for (;;) {
        DisableCpuInterrupts();
        if (!*m) {
            *m = 1;
            EnableCpuInterrupts();
            return;
        }
        EnableCpuInterrupts();
        TaskIdleWait();
    }
}

void MutexUnlock(volatile unsigned *m)
{
    DisableCpuInterrupts();
    *m = 0;
    EnableCpuInterrupts();
}

static volatile unsigned testLock, testCount;

static void TestWorker(unsigned arg)
{
    (void)arg;
    for (unsigned i = 0; i < 20; i++) {
        MutexLock(&testLock);
        unsigned v = testCount;
        ThreadSleep(1);
        testCount = v + 1;
        MutexUnlock(&testLock);
    }
}

void ThreadTest(TaskLog log)
{
    if (!ProcessBegin()) {
        log("STOP TASKTEST FIRST");
        return;
    }
    testLock = testCount = 0;
    unsigned a = ThreadCreate(TestWorker, 0), b = ThreadCreate(TestWorker, 0);
    ThreadJoin(a);
    ThreadJoin(b);
    log(a && b && testCount == 40 ? "OK THREAD JOIN MUTEX COUNT 40" : "FAIL THREAD TEST");
    TaskStop();
}

unsigned TaskCurrentPid(void)
{
    return TaskActive ? threads[current].pid : 1;
}

unsigned TaskCurrentTid(void)
{
    return TaskActive ? threads[current].tid : 1;
}
