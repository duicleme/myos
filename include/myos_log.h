#pragma once
typedef void (*LogLine)(const char *line);

// Fixed-width register dumps are shared by the boot console and diagnostics.
static inline void LogHex(LogLine log, const char *label, unsigned long long value)
{
    char line[64];
    unsigned pos = 0;
    while (pos < sizeof(line) - 17 && *label)
        line[pos++] = *label++;
    for (unsigned shift = 64; shift; shift -= 4)
        line[pos++] = "0123456789ABCDEF"[(value >> (shift - 4)) & 15];
    line[pos] = 0;
    log(line);
}
