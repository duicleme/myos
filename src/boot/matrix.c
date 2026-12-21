#include "boot_display.h"
#include "graphics.h"
#include "task.h"
#include "shell.h"

/* Stage 19: workers own disjoint columns; renderer alone writes GOP. */
#define MATRIX_COLS 240u
static volatile unsigned matrixStop, matrixLock;
static unsigned matrixCols, matrixRows, matrixWorkers, matrixScale;
static unsigned heads[MATRIX_COLS], shown[MATRIX_COLS], seeds[MATRIX_COLS];

static void MatrixWorker(unsigned id)
{
    while (!matrixStop) {
        MutexLock(&matrixLock);
        for (unsigned c = id; c < matrixCols; c += matrixWorkers) {
            seeds[c] = seeds[c] * 1664525u + 1013904223u;
            heads[c] = (heads[c] + 1) % (matrixRows + 12);
        }
        MutexUnlock(&matrixLock);
        ThreadSleep(2 + id % 7);
    }
}

static void MatrixRenderer(unsigned arg)
{
    const Framebuffer *fb = BootFramebuffer();
    unsigned snapshot[MATRIX_COLS], randoms[MATRIX_COLS];
    (void)arg;
    while (!matrixStop) {
        MutexLock(&matrixLock);
        for (unsigned c = 0; c < matrixCols; c++) {
            snapshot[c] = heads[c];
            randoms[c] = seeds[c];
        }
        MutexUnlock(&matrixLock);
        for (unsigned c = 0; c < matrixCols; c++) {
            unsigned h = snapshot[c], old = shown[c];
            if (h == old)
                continue;
            for (unsigned d = 0; d < 12; d++) {
                if (old >= d && old - d < matrixRows)
                    FillRect(fb, c * 6 * matrixScale, (old - d) * 9 * matrixScale, 6 * matrixScale,
                             9 * matrixScale, 0);
            }
            for (unsigned d = 0; d < 12; d++) {
                if (h >= d && h - d < matrixRows) {
                    char s[2];
                    s[0] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ"[(randoms[c] + d * 17u) % 36];
                    s[1] = 0;
                    unsigned green = 240 - d * 17;
                    DrawText(fb, s, c * 6 * matrixScale, (h - d) * 9 * matrixScale, matrixScale,
                             GfxRGB(fb, d == 0 ? 0xcaffcf : green << 8), 1);
                }
            }
            shown[c] = h;
        }
        ThreadSleep(2);
    }
}

void MatrixRun(unsigned workers, unsigned char (*scan)(void), TaskLog log)
{
    const Framebuffer *fb = BootFramebuffer();
    unsigned slots[17], n = 0;
    if (!ProcessBegin()) {
        log("STOP TASKTEST FIRST");
        return;
    }
    matrixWorkers = workers;
    matrixScale = UiScale(fb, fb->width >= 900 ? 2u : 1u);
    matrixCols = fb->width / (6 * matrixScale);
    if (matrixCols > MATRIX_COLS)
        matrixCols = MATRIX_COLS;
    matrixRows = fb->height / (9 * matrixScale);
    matrixStop = matrixLock = 0;
    for (unsigned c = 0; c < matrixCols; c++) {
        seeds[c] = c * 7919u + 17;
        heads[c] = seeds[c] % (matrixRows + 12);
        shown[c] = ~0u;
    }
    FillRect(fb, 0, 0, fb->width, fb->height, 0);
    for (unsigned i = 0; i < workers; i++)
        slots[n++] = ThreadCreate(MatrixWorker, i);
    slots[n++] = ThreadCreate(MatrixRenderer, 0);
    while (scan() != 1) {
    }
    matrixStop = 1;
    for (unsigned i = 0; i < n; i++)
        ThreadJoin(slots[i]);
    TaskStop();
    log(SHELL_BANNER);
    log("MATRIX EXIT - THREAD SLOTS RELEASED");
}
