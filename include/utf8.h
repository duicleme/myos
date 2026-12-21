#pragma once
#ifdef _MSC_VER
#define UTF8_INLINE __inline
#else
#define UTF8_INLINE inline
#endif
// Validates one UTF-8 scalar; zero means invalid or truncated.
// No platform CRT, heap, locale or font dependency.
static UTF8_INLINE int Utf8Decode(const unsigned char *p, unsigned n, unsigned *scalar)
{
    unsigned a, b, c, d;
    if (!n)
        return 0;
    a = p[0];
    if (a < 0x80) {
        *scalar = a;
        return 1;
    }
    if (a < 0xc2 || a > 0xf4 || n < 2)
        return 0;
    b = p[1];
    if ((b & 0xc0) != 0x80)
        return 0;
    if (a < 0xe0) {
        *scalar = ((a & 31) << 6) | (b & 63);
        return 2;
    }
    if (n < 3 || (a == 0xe0 && b < 0xa0) || (a == 0xed && b >= 0xa0))
        return 0;
    c = p[2];
    if ((c & 0xc0) != 0x80)
        return 0;
    if (a < 0xf0) {
        *scalar = ((a & 15) << 12) | ((b & 63) << 6) | (c & 63);
        return 3;
    }
    if (n < 4 || (a == 0xf0 && b < 0x90) || (a == 0xf4 && b >= 0x90))
        return 0;
    d = p[3];
    if ((d & 0xc0) != 0x80)
        return 0;
    *scalar = ((a & 7) << 18) | ((b & 63) << 12) | ((c & 63) << 6) | (d & 63);
    return 4;
}

static UTF8_INLINE int Utf8TextScalar(unsigned c)
{
    // Permit HTML form feed in addition to standard text whitespace.
    return c == 9 || c == 10 || c == 12 || c == 13 || (c >= 32 && c != 127);
}

static UTF8_INLINE int Utf8TextValid(const unsigned char *p, unsigned n)
{
    unsigned i = 0;
    while (i < n) {
        unsigned c;
        int k = Utf8Decode(p + i, n - i, &c);
        if (!k || !Utf8TextScalar(c))
            return 0;
        i += (unsigned)k;
    }
    return 1;
}

static UTF8_INLINE int Utf8HasBom(const unsigned char *p, unsigned n)
{
    return n >= 3 && p[0] == 0xef && p[1] == 0xbb && p[2] == 0xbf;
}

// Accept a valid prefix ending mid-scalar only if data continues on disk.
static UTF8_INLINE int Utf8TextPrefix(const unsigned char *p, unsigned n, int more)
{
    unsigned i = 0;
    while (i < n) {
        unsigned c;
        int k = Utf8Decode(p + i, n - i, &c);
        if (!k) {
            unsigned left = n - i, a = p[i];
            unsigned expected = a >= 0xc2 && a <= 0xdf   ? 2
                                : a >= 0xe0 && a <= 0xef ? 3
                                : a >= 0xf0 && a <= 0xf4 ? 4
                                                         : 0;
            if (!more || !expected || left >= expected)
                return 0;
            for (unsigned j = 1; j < left; j++)
                if ((p[i + j] & 0xc0) != 0x80)
                    return 0;
            if (left > 1 && ((a == 0xe0 && p[i + 1] < 0xa0) || (a == 0xed && p[i + 1] >= 0xa0) ||
                             (a == 0xf0 && p[i + 1] < 0x90) || (a == 0xf4 && p[i + 1] >= 0x90)))
                return 0;
            return 1;
        }
        if (!Utf8TextScalar(c))
            return 0;
        i += (unsigned)k;
    }
    return 1;
}
