#pragma once
typedef void (*TaskLog)(const char *);
void TaskStart(void);
void TaskStop(void);
void TaskStatus(TaskLog log);
void TaskInfo(TaskLog log);
void *TaskSchedule(void *frame);
int ProcessBegin(void);
unsigned ThreadCreate(void (*entry)(unsigned), unsigned arg);
void ThreadSleep(unsigned ticks);
void ThreadJoin(unsigned slot);
void MutexLock(volatile unsigned *m);
void MutexUnlock(volatile unsigned *m);
void ProcessInfo(TaskLog log);
void ThreadList(TaskLog log);
void ThreadTest(TaskLog log);
void MatrixRun(unsigned workers, unsigned char (*scan)(void), TaskLog log);
unsigned TaskCurrentPid(void);
unsigned TaskCurrentTid(void);
