/* One cooperative GUI transfer. All FAT and NIC operations stay on the BSP.
   Transfer code yields only at socket polls or completed buffer boundaries. */
#include <intrin.h>
typedef unsigned long long Clock;
static __declspec(align(16)) unsigned char jobStack[131072];
static void *mainSp, *jobSp;
extern void FtpSwap(void **save, void *restore, void (*start)(void));

static struct {
    int active, put, cancel, done, ok, known;
    unsigned bytes, total, lastYield;
    Clock slice, paint;
    char local[1024], remote[256];
} job;

int FtpUiBusy(void)
{
    return job.active;
}

void FtpUiCancel(void)
{
    if (job.active)
        job.cancel = 1;
}

unsigned FtpUiProgress(void)
{
    if (job.ok)
        return 100;
    if (!job.known || !job.total)
        return 0;
    unsigned pct = (unsigned)((Clock)job.bytes * 100 / job.total);
    return pct > 99 ? 99 : pct;
}

static int progressPulse(unsigned bytes, unsigned total, int known)
{
    job.bytes = bytes;
    job.total = total;
    job.known = known;
    if (!job.cancel && (__rdtsc() - job.slice >= 4000000ULL || bytes - job.lastYield >= 16384)) {
        job.lastYield = bytes;
        FtpSwap(&jobSp, mainSp, 0);
    }
    return job.cancel;
}

static void transferTask(void)
{
    FtpSetPulse(progressPulse);
    job.ok = job.put ? FtpRunList(FTP_PUT, job.local, job.remote, info)
                     : FtpRun(FTP_GET, job.remote, job.local, info);
    FtpSetPulse(0);
    job.done = 1;
    FtpSwap(&jobSp, mainSp, 0);
}

static void queueTransfer(int put, const char *path, const char *name)
{
    if (job.active)
        return;
    if (FtpPasswordPending()) {
        info("Finish terminal login first");
        return;
    }
    job.done = job.cancel = job.known = job.ok = 0;
    job.total = job.bytes = job.lastYield = 0;
    job.paint = 0;
    job.put = put;
    job.active = 1;
    jobSp = 0;
    str(job.local, sizeof job.local, path);
    str(job.remote, sizeof job.remote, name);
    FatFtpLock(1);
}

int FtpUiTick(void)
{
    if (!job.active)
        return 0;
    if (job.cancel && !jobSp)
        job.done = 1;
    if (!job.done) {
        FatFtpContext(1);
        job.slice = __rdtsc();
        FtpSwap(&mainSp, jobSp ? jobSp : jobStack + sizeof jobStack, jobSp ? 0 : transferTask);
        FatFtpContext(0);
    }
    if (job.done) {
        job.active = 0;
        FatFtpLock(0);
        wipe((char *)jobStack, sizeof jobStack);
        if (job.ok) {
            if (job.put) {
                listed();
                info("Upload 100% - complete");
            } else {
                u.changed = 1;
                localList();
                info("Download 100% - complete");
            }
        } else if (job.cancel)
            info(job.put ? "Canceled - check partial server file" : "Download canceled");
        return 1;
    }
    Clock now = __rdtsc();
    if (!job.paint || now - job.paint > 130000000ULL) {
        job.paint = now;
        return 1;
    }
    return 0;
}

static char *addNumber(char *p, unsigned n)
{
    if (n >= 10)
        p = addNumber(p, n / 10);
    *p++ = (char)('0' + n % 10);
    return p;
}

static void progressBar(const Framebuffer *f, int s, int ww, int h)
{
    char line[64], *p = line;
    unsigned pct = FtpUiProgress();
    const char *dir = job.put ? "UP " : "DOWN ";
    while (*dir)
        *p++ = *dir++;
    if (job.known) {
        p = addNumber(p, pct);
        *p++ = '%';
        *p++ = ' ';
    }
    p = addNumber(p, job.bytes);
    if (job.known) {
        *p++ = '/';
        p = addNumber(p, job.total);
    }
    *p++ = ' ';
    *p++ = 'B';
    *p = 0;
    fill(f, s, 0, h - 47, ww, 47, 0x102237);
    draw(f, s, 5, h - 43, ww - 10, mint, line);
    int w = ww - 62;
    fill(f, s, 5, h - 30, w, 8, 0x30465c);
    int x = 0, width = (int)((unsigned)w * pct / 100);
    if (!job.known) {
        width = w / 5;
        x = (int)((__rdtsc() / 15000000ULL) % (unsigned)(w - width));
    }
    fill(f, s, 5 + x, h - 30, width, 8, job.put ? 0xffb56b : 0x44d7c3);
    button(f, s, ww - 52, h - 34, 49, "Cancel", !job.cancel);
    draw(f, s, 5, h - 13, ww - 10, ink, job.cancel ? "Canceling..." : job.remote);
}
