#pragma once

static inline int TextEqual(const char *a, const char *b)
{
    while (*a && *a == *b) {
        ++a;
        ++b;
    }
    return *a == *b;
}

static inline int TextStartsWith(const char *text, const char *prefix)
{
    while (*prefix)
        if (*text++ != *prefix++)
            return 0;
    return 1;
}

static inline unsigned TextLength(const char *s)
{
    unsigned length = 0;
    while (s[length])
        ++length;
    return length;
}
