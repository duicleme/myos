#pragma once
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <stdint.h>
void *VideoAlloc(size_t n);
void *VideoResize(void *p,size_t n);
void VideoFree(void *p);
#define malloc VideoAlloc
#define free VideoFree
#define realloc VideoResize
