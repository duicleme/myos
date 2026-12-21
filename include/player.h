#pragma once
#include "wm.h"
int VideoPath(const char *p);
int VideoQueue(const char *p);
int VideoPending(void);
int VideoWake(void);
int VideoTick(void);
void VideoStart(void);
void VideoClose(void);
void VideoPaint(Window *, const Framebuffer *);
void VideoEvent(Window *, WmEvent);
void VideoClock(unsigned long long ticks);
int VideoDesktop(void);
void MoviePauseAudio(int pause);
int MovieAudio(const unsigned char *p, unsigned n);
void MovieStopAudio(void);
int MovieElapsed(void);
int MovieSoundActive(void);
void VideoStats(void (*log)(const char *));
