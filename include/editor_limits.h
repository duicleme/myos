#pragma once
// Keep the FAT reader, built-in editor and Ring 3 mailbox on one limit.
#define ED_MAX 8388608
#define ED_MAIL_RVA 0x80000
#define ED_MAIL_BYTES (4 * ED_MAX + 65536)
