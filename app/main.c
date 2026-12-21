#include "editor_ipc.h"
Editor *localEditor;
static EditorMail *box;
extern unsigned FileGate(unsigned write);

static void str(char *dst, const char *src, int cap)
{
    int i = 0;
    while (i + 1 < cap && src[i]) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = 0;
}

const char *EditorRead(const char *path, char *out, int *length)
{
    str(box->name, path, 1024);
    if (FileGate(0))
        return box->message;
    *length = box->state.n;
    str(out, box->state.data, ED_MAX + 1);
    return 0;
}

const char *EditorWrite(const char *path, const char *original, int oldN, const char *text, int n)
{
    str(box->name, path, 1024);
    str(box->state.original, original, ED_MAX + 1);
    str(box->state.data, text, ED_MAX + 1);
    box->state.n = n;
    box->previous = oldN;
    return FileGate(1) ? box->message : 0;
}

unsigned AppMain(EditorMail *m)
{
    box = m;
    localEditor = &m->state;
    ed.msg = 0;
    if (m->op == APP_INIT)
        EditorStart();
    else if (m->op == APP_KEY)
        EditorKey(m->a, m->b);
    else if (m->op == APP_ACTION)
        EditorAction(m->a);
    else
        return 1;
    if (ed.msg != m->message)
        str(m->message, ed.msg ? ed.msg : "", 80);
    ed.msg = 0;
    return ED_MAGIC;
}
