#pragma once
#include "myos_log.h"
typedef int (*FatRead)(unsigned long long, unsigned char *);
typedef int (*FatRun)(unsigned long long, unsigned char *, unsigned);
void FatSetBulk(FatRead, FatRun);
int Fat32Probe(FatRead read, unsigned int sector, unsigned long long count, LogLine log);
typedef int (*FatWrite)(unsigned long long, const unsigned char *);
int Fat32FormatDisk(FatRead read, FatWrite write, unsigned int sector, unsigned long long count,
                    LogLine log);

int Fat32WriteTest(FatRead read, FatWrite write, unsigned int sector, unsigned long long count,
                   LogLine log);
int FatShellMount(FatRead r, FatWrite w, unsigned int s, unsigned long long count);
void FatShellCommand(char *line, LogLine log);

typedef struct {
    char name[256];
    unsigned cluster, size;
    int folder;
} FatItem;

// Returns count, -1 for no volume, -2 for read failure.
int FatList(unsigned dir, FatItem *out, int capacity, int *more);
enum { FAT_BROWSER_LIMIT = 512 };
// Both graphical browsers use this limit and the same folders-first order.
int FatBrowse(unsigned dir, FatItem out[FAT_BROWSER_LIMIT], int *more);
int FatPreview(const FatItem *item, unsigned char *bytes);

enum { FM_NEW = 100, FM_COPY, FM_CUT, FM_PASTE, FM_RENAME, FM_DELETE, FM_INFO };

const char *FatManage(int op, unsigned dir, const FatItem *source, unsigned target,
                      const char *name);
const char *FatReadText(const char *path, char *out, int *length, int capacity);
const char *FatWriteText(const char *path, const char *original, int oldN, const char *text, int n);
int FatPrompt(char path[1024]);

// One foreground download; create-only, published after complete response.
const char *FatDownloadBegin(const char *path);
int FatDownloadWrite(const unsigned char *bytes, unsigned count);
int FatDownloadFinish(void);
int FatDownloadAbort(void);
// Foreground binary upload reader (does not modify the volume).
void FatFtpLock(int busy);
void FatFtpContext(int enter);
int FatFtpBusy(void);
int FatUploadBegin(const char *path, unsigned *size);
int FatUploadRead(unsigned char *bytes, unsigned capacity);
void FatUploadClose(void);
int FatDirectory(const char *path, unsigned *cluster);

// Executable files share the editor staging buffer. Consume a read before reusing it.
const unsigned char *ReadElf(const char *path, unsigned *size);
int SaveElf(const unsigned char *binary, unsigned size);
int EditorFileStatus(const char *path);
int InstallEditorFile(const unsigned char *binary, unsigned size);

unsigned FatUploadClusterBytes(void);
int FatUploadIndex(unsigned *map, unsigned count);
int FatUploadBlock(const unsigned *map, unsigned offset, unsigned char *out, unsigned bytes);
