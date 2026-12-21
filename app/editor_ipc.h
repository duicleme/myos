#pragma once
#include "../include/editor.h"
#define ED_MAGIC 0x75454454u

enum { APP_INIT = 1, APP_KEY, APP_ACTION };

typedef struct {
    unsigned op;
    int a, b;
    Editor state;
    char message[80], name[1024];
    int previous;
} EditorMail;

// Compile-time check against the reserved page-mapped mailbox.
typedef char EditorMailFits[(sizeof(EditorMail) <= ED_MAIL_BYTES) ? 1 : -1];
