#include "editor.h"
#include "fat32.h"
#include "utf8.h"
static int changed;

const char *EditorRead(const char *path, char *out, int *length)
{
    return FatReadText(path, out, length, ED_MAX);
}

const char *EditorWrite(const char *path, const char *original, int oldN, const char *text, int n)
{
    if (n < 0 || n > ED_MAX || !Utf8TextValid((const unsigned char *)text, (unsigned)n))
        return "Not UTF-8 text / binary";
    const char *error = FatWriteText(path, original, oldN, text, n);
    if (!error)
        changed = 1;
    return error;
}

int EditorDiskChanged(void)
{
    int result = changed;
    changed = 0;
    return result;
}
