#pragma once
#include <stddef.h>
#include "network.h"
typedef int (*TlsRead)(void *, unsigned char *, size_t);
typedef int (*TlsWrite)(void *, const unsigned char *, size_t);
/* -1 = rejected, 0 = continue, 1 = complete authenticated HTTP frame. */
typedef int (*TlsOutput)(NetworkLog, const unsigned char *, unsigned);
void TlsClock(void *runtime);
int TlsGet(const char *name, const unsigned char *req, unsigned len, TlsRead rd, TlsWrite wr,
           void *ctx, TlsOutput output, NetworkLog log);
