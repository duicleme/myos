// Single synchronous decoder. No OS threads, file logging or wall clock.
extern "C" void *VideoAlloc(size_t);
extern "C" void VideoFree(void *);

void *operator new(size_t n)
{
    return VideoAlloc(n);
}

void *operator new[](size_t n)
{
    return VideoAlloc(n);
}

void operator delete(void *p) noexcept
{
    VideoFree(p);
}

void operator delete(void *p, size_t) noexcept
{
    VideoFree(p);
}

void operator delete[](void *p) noexcept
{
    VideoFree(p);
}

void operator delete[](void *p, size_t) noexcept
{
    VideoFree(p);
}

extern "C" {
void *malloc(size_t n)
{
    return VideoAlloc(n);
}

void free(void *p)
{
    VideoFree(p);
}

int _purecall()
{
    return -1;
}

int absent()
{
    return 0;
}

int freq(long long *p)
{
    *p = 3000000000LL;
    return 1;
}

unsigned __int64 __rdtsc();
#pragma intrinsic(__rdtsc)

int ticks(long long *p)
{
    *p = __rdtsc();
    return 1;
}

void uni(unsigned char *p)
{
    for (int i = 0; i < 48; i++)
        p[i] = 0;
    p[32] = 1;
}

void *__imp_GetSystemInfo = (void *)uni;
void *__imp_QueryPerformanceCounter = (void *)ticks;
void *__imp_QueryPerformanceFrequency = (void *)freq;
void *__imp_CloseHandle = (void *)absent;
void *__imp_InitializeCriticalSection = (void *)absent;
void *__imp_EnterCriticalSection = (void *)absent;
void *__imp_LeaveCriticalSection = (void *)absent;
void *__imp_DeleteCriticalSection = (void *)absent;
void *__imp_SetEvent = (void *)absent;
void *__imp_WaitForSingleObject = (void *)absent;
void *__imp_CreateEventA = (void *)absent;
void *__imp_Sleep = (void *)absent;
void *__imp_WaitForMultipleObjects = (void *)absent;
void *__imp_CreateThread = (void *)absent;
void *__imp_GetCurrentThread = (void *)absent;
void *__imp_ResetEvent = (void *)absent;
void *__imp_ReleaseSemaphore = (void *)absent;
void *__imp_CreateSemaphoreA = (void *)absent;

int _ftime64_s(char *p)
{
    for (int i = 0; i < 16; i++)
        p[i] = 0;
    return 0;
}

int _localtime64_s(int *p)
{
    for (int i = 0; i < 9; i++)
        p[i] = 0;
    return 1;
}

int __stdio_common_vsnprintf_s(long long, char *p, size_t n)
{
    if (p && n)
        *p = 0;
    return 0;
}

int strncpy_s(char *p, size_t n, const char *s, size_t count)
{
    if (!p || !n)
        return 1;
    size_t i = 0;
    while (i + 1 < n && i < count && s[i]) {
        p[i] = s[i];
        i++;
    }
    p[i] = 0;
    return 0;
}

int __acrt_iob_func()
{
    return 0;
}

int __stdio_common_vfprintf()
{
    return 0;
}

int strftime()
{
    return 0;
}

int fclose()
{
    return 0;
}

int fflush()
{
    return 0;
}

int fseek()
{
    return 0;
}

int fwrite()
{
    return 0;
}

int fopen_s(void **p)
{
    *p = 0;
    return 1;
}

#pragma comment(linker, "/alternatename:ceil=AvCeil")
#pragma comment(linker, "/alternatename:log=AvLog")

double AvCeil(double x)
{
    long long i = (long long)x;
    return (double)(i + (x > i));
}

double AvLog(double x)
{
    if (x <= 0)
        return -1e30;
    int k = 0;
    while (x >= 2 && k < 1024) {
        x *= .5;
        k++;
    }
    while (x < 1 && k > -1075) {
        x *= 2;
        k--;
    }
    double y = (x - 1) / (x + 1), sum = 0;
    for (int i = 1; i < 39; i += 2) {
        sum += y / i;
        y *= ((x - 1) / (x + 1)) * ((x - 1) / (x + 1));
    }
    return 2 * sum + k * .6931471805599453;
}
}
