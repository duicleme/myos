/* One foreground stream. Keep decoder scratch out of the kernel stack. */
#define MINIMP3_ONLY_MP3
#define MINIMP3_NO_SIMD
#define MINIMP3_IMPLEMENTATION
#ifdef _MSC_VER
#pragma warning(push, 0)
#ifndef MYOS_SOUND_HOST_TEST
int _fltused = 0;
#endif
#endif
#include "minimp3.h"
#ifdef _MSC_VER
#pragma warning(pop)
#endif
static mp3dec_t dec;
static B inputMp[16384];
static short pcmMp[MINIMP3_MAX_SAMPLES_PER_FRAME];
static U availMp, offsetMp, leftMp, usedMp, countMp, rateMp;
static Q sentMp;
static int isMp, endMp;
static const char *mpError;

static int mpFail(const char *msg)
{
    mpError = msg;
    return 0;
}

static int mpRefill(void)
{
    if (offsetMp && availMp)
        memmove(inputMp, inputMp + offsetMp, availMp);
    offsetMp = 0;
    U n = (U)sizeof(inputMp) - availMp;
    if (n > leftMp)
        n = leftMp;
    if (n && mpRead(inputMp + availMp, n) != (int)n)
        return mpFail("MP3 READ ERROR");
    availMp += n;
    leftMp -= n;
    return 1;
}
#ifdef MYOS_SMP
static int aacMode;
int AacBegin(int, int);
int AacRead(B *, int, short *, int, int);
#endif
static int mpNext(void)
{
#ifdef MYOS_SMP
    if (aacMode) {
        B hdr[2];
        if (!leftMp) {
            endMp = 1;
            return 0;
        }
        if (leftMp < 2 || mpRead(hdr, 2) != 2)
            return mpFail("AAC HEADER");
        U size = hdr[0] + 256u * hdr[1];
        leftMp -= 2;
        if (!size || size > 8192 || size > leftMp || mpRead(inputMp, size) != (int)size)
            return mpFail("AAC SIZE");
        memset(inputMp + size, 0, 64);
        if (!AacRead(inputMp, (int)size, pcmMp, (int)channels, (int)rateMp))
            return mpFail("AAC DECODE");
        leftMp -= size;
        usedMp = 0;
        countMp = 1024;
        return 1;
    }
#endif
    for (int tries = 0; tries < 16; tries++) {
        if (availMp < 8192 && leftMp && !mpRefill())
            return 0;
        if (!availMp || (availMp == 128 && !leftMp && !memcmp(inputMp + offsetMp, "TAG", 3))) {
            endMp = 1;
            return 0;
        }
        mp3dec_frame_info_t info = {0};
        int n = mp3dec_decode_frame(&dec, inputMp + offsetMp, (int)availMp, pcmMp, &info);
        U step = (U)info.frame_bytes;
        if (!step || step > availMp)
            return mpFail("INVALID MP3 FRAME");
        offsetMp += step;
        availMp -= step;
        if (!n) {
            if (!info.hz && !leftMp && !availMp && sentMp) {
                endMp = 1;
                return 0;
            }
            continue;
        }
        if (info.layer != 3 || (info.hz != 44100 && info.hz != 48000))
            return mpFail("USE MP3 44100 OR 48000 HZ");
        if (rateMp && rateMp != (U)info.hz)
            return mpFail("MP3 RATE CHANGED");
        rateMp = (U)info.hz;
        fmt = rateMp == 48000 ? 17 : 0x4011;
        channels = (U)info.channels;
        usedMp = 0;
        countMp = (U)n;
        return 1;
    }
    return mpFail("INVALID MP3 DATA");
}

static int mpStart(U size)
{
    offsetMp = availMp = rateMp = countMp = usedMp = 0;
    sentMp = 0;
    endMp = 0;
    mpError = 0;
    leftMp = size;
#ifdef MYOS_SMP
    aacMode = 0;
#endif
    memset(&dec, 0, sizeof(dec));
    mp3dec_init(&dec);
    if (!mpRefill())
        return 0;
    if (availMp >= 10 && !memcmp(inputMp, "ID3", 3)) {
        U tag = 0;
        for (int j = 6; j < 10; j++) {
            if (inputMp[j] & 128)
                return mpFail("BAD ID3 SIZE");
            tag = (tag << 7) | inputMp[j];
        }
        tag += 10;
        if (tag > size || tag > 32u * 1024 * 1024)
            return mpFail("BAD OR LARGE ID3 TAG");
        while (tag > availMp) {
            tag -= availMp;
            availMp = 0;
            if (!mpRefill())
                return 0;
        }
        offsetMp = tag;
        availMp -= tag;
    }
    return mpNext();
}

static int mpBlock(short *dst)
{
    for (U i = 0; i < 1024; i++) {
        if (usedMp == countMp && (endMp || !mpNext())) {
            memset(dst + 2 * i, 0, (1024 - i) * 4);
            return !mpError;
        }
        short *p = pcmMp + usedMp * channels;
        dst[i * 2] = (short)(p[0] * (int)volume / 100);
        dst[i * 2 + 1] = (short)(p[channels - 1] * (int)volume / 100);
        usedMp++;
        sentMp++;
    }
    return 1;
}

static int mpExtension(const char *s)
{
    size_t n = strlen(s);
    return n >= 4 && s[n - 4] == '.' && (s[n - 3] | 32) == 'm' && (s[n - 2] | 32) == 'p' &&
           s[n - 1] == '3';
}
