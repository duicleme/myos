#pragma once
#include "wm.h"
void FilesStart(void);
int FilesPath(char path[1024]);
void FilesPaint(Window *w, const Framebuffer *f);
int FilesEvent(Window *w, WmEvent e, int down);
#include "ui.h"
int FilesMenu(Menu *p, Window *w, int x, int y, int keyboard);
void FilesAction(int id);
int FilesModal(void);
const char *FilesTakeText(void);
void FilesRefresh(void);
void FilesCurrentDirectory(void);
