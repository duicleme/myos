#pragma once
#include "wm.h"
typedef int (*FtpFilesPath)(char path[1024]);
void FtpUiStart(FtpFilesPath filesPath);
int FtpUiBusy(void);
int FtpUiTick(void);
unsigned FtpUiProgress(void);
void FtpUiCancel(void);
void FtpUiClose(void);
int FtpUiEvent(Window *w, WmEvent e);
void FtpUiPaint(Window *w, const Framebuffer *f);
int FtpUiModal(void);
int FtpUiDiskChanged(void);
