#pragma once

typedef struct {
    unsigned char *yuv, *mp3;
    unsigned width, height, pitch, lines, x, y, samples, index, ms, totalMs, audioBytes, audioType;
    unsigned hardware, fullRange, matrix;
} Movie;

extern Movie movie;
void *VideoAlloc(unsigned long long n);
void VideoFree(void *p);
const char *MovieOpen(unsigned char *file, unsigned size);
int MovieNext(void);
int MovieCanPrepare(void);
void MoviePrepare(void);
void MovieClose(void);
unsigned MovieMemory(void);

const char *MovieStream(unsigned size, int (*readBytes)(unsigned, unsigned char *, unsigned));
