#pragma once
#include "editor_limits.h"
// Layout of the one-process application memory mapping.
#define PT_COUNT ((ED_MAIL_RVA + ED_MAIL_BYTES + 65536 + 2097151) / 2097152)
#define PAGES (PT_COUNT * 512)
#define TABLE_PAGES (3 + PT_COUNT)
#define STACK (PAGES - 4)
typedef char
    EditorMappingFits[(ED_MAIL_RVA + ED_MAIL_BYTES <= (STACK - 1) * 4096 && PT_COUNT <= 512) ? 1
                                                                                             : -1];
