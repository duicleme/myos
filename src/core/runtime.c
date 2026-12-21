#include <intrin.h>
#pragma intrinsic(__movsb, __stosb)
typedef unsigned long long Size;

void *memcpy(void *dst, const void *src, Size n)
{
    __movsb((unsigned char *)dst, (const unsigned char *)src, n);
    return dst;
}

void *memset(void *dst, int value, Size n)
{
    __stosb((unsigned char *)dst, (unsigned char)value, n);
    return dst;
}

Size strlen(const char *s)
{
    Size n = 0;
    while (s[n])
        n++;
    return n;
}

int memcmp(const void *a, const void *b, Size n)
{
    const unsigned char *x = a, *y = b;
    while (n--) {
        if (*x != *y)
            return (int)*x - (int)*y;
        x++;
        y++;
    }
    return 0;
}

void *memmove(void *d, const void *s, Size n)
{
    unsigned char *x = d;
    const unsigned char *y = s;
    if (x < y)
        return memcpy(d, s, n);
    while (n) {
        n--;
        x[n] = y[n];
    }
    return d;
}
