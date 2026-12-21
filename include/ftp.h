#pragma once
#include "fat32.h"
#include "network.h"
typedef int (*FtpPulse)(unsigned done, unsigned total, int known);
void FtpSetPulse(FtpPulse pulse);
#define FTP_MAX_ITEMS 256

typedef struct {
    char name[256];
    unsigned size;
    int folder;
} FtpItem;

enum { FTP_LIST, FTP_CD, FTP_GET, FTP_PUT, FTP_MKDIR, FTP_DELETE, FTP_RMDIR, FTP_RENAME };

int FtpLogin(const char *host, unsigned port, const char *user, const char *password,
             NetworkLog log);
int FtpLoginList(const char *, unsigned, const char *, const char *, NetworkLog);
int FtpRunList(int, const char *, const char *, NetworkLog);
void FtpLogout(void);
int FtpConnected(void);
unsigned FtpRevision(void);
const char *FtpPath(void);
const char *FtpHost(void);
int FtpRun(int op, const char *a, const char *b, NetworkLog log);
const FtpItem *FtpItems(int *count, int *more);
int FtpCommand(const char *line,
               NetworkLog log); /* 0 unrecognized, 1 handled, 2 password required */
int FtpPasswordPending(void);
int FtpPassword(const char *password, NetworkLog log);
void FtpCancelPassword(void);
