#pragma once

/* Coefficients scaled by 256. BT.709 for untagged HD, BT.601 for SD. */
typedef struct {
    int black, gain, rv, gu, gv, bu;
} YuvMatrix;

static inline YuvMatrix yuvMatrix(unsigned tag, unsigned full, unsigned height)
{
    int hd = tag == 1 || ((tag == 0 || tag == 2) && height > 576);
    if (full)
        return hd ? (YuvMatrix){0, 256, 403, 48, 120, 475} : (YuvMatrix){0, 256, 359, 88, 183, 454};
    return hd ? (YuvMatrix){16, 298, 459, 55, 136, 541} : (YuvMatrix){16, 298, 409, 100, 208, 516};
}

static inline unsigned clamp8(int c)
{
    return c < 0 ? 0 : c > 255 ? 255 : (unsigned)c;
}

static inline unsigned yuvRgb(const YuvMatrix *m, int y, int u, int v)
{
    int l = m->gain * (y - m->black) + 128;
    u -= 128;
    v -= 128;
    return (clamp8((l + m->rv * v) >> 8) << 16) | (clamp8((l - m->gu * u - m->gv * v) >> 8) << 8) |
           clamp8((l + m->bu * u) >> 8);
}
