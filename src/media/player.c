#include "player.h"
#include "gpu.h"
#include "movie.h"
#include "yuv.h"
#include "graphics.h"
#include "font.h"
#include "fat32.h"
#include "sound.h"
#include "smp.h"
#include <intrin.h>
#include <string.h>
typedef unsigned U;
typedef unsigned long long Q;
typedef unsigned char B;
static char pending[1024], current[1024];
static Q origin, pauseAt, ticksMs = 3000000;
static int playing, paused;

static struct {
    U width, height, frames, painted, lastPaint, maxLate, elapsed, audioClock, fastUntil,
        fastPaints;
} stats;

void VideoStats(void (*log)(const char *))
{
    const char *label[] = {"WIDTH ",       "HEIGHT ",      "DECODED ", "PAINTED ",
                           "FAST PAINTS ", "MAX LATE MS ", "PLAY MS "};
    U values[] = {stats.width,      stats.height,  stats.frames, stats.painted,
                  stats.fastPaints, stats.maxLate, stats.elapsed};
    for (U i = 0; i < sizeof values / sizeof values[0]; i++) {
        char line[40], digits[12];
        U j = 0, n = 0, v = values[i];
        while (label[i][j]) {
            line[j] = label[i][j];
            j++;
        }
        do {
            digits[n++] = (char)('0' + v % 10);
            v /= 10;
        } while (v);
        while (n)
            line[j++] = digits[--n];
        line[j] = 0;
        log(line);
    }
    if (stats.frames)
        log(stats.audioClock ? "CLOCK HDA" : "CLOCK TSC");
}

static const char *message = "Open an MP4 from Files";

void VideoClock(Q ticks)
{
    if (ticks > 100000 && ticks < 10000000)
        ticksMs = ticks;
}

int VideoPath(const char *p)
{
    size_t n = strlen(p);
    return n >= 4 && p[n - 4] == '.' && (p[n - 3] | 32) == 'm' && (p[n - 2] | 32) == 'p' &&
           p[n - 1] == '4';
}

int VideoQueue(const char *p)
{
    size_t n = strlen(p);
    if (!n || n >= sizeof pending)
        return 0;
    memcpy(pending, p, n + 1);
    return 1;
}

int VideoPending(void)
{
    return pending[0] != 0;
}

#define CACHE_BYTES 262144u
static U *clusters, cacheBase, cacheLen, streamSize;
static B *cache;
static int streaming;

static int readVideo(U off, B *out, U n)
{
    if (off > streamSize || n > streamSize - off) return 0;
    while (n) {
        if (off < cacheBase || off - cacheBase >= cacheLen) {
            cacheBase = off & ~(CACHE_BYTES - 1);
            U size = streamSize - cacheBase;
            if (size > CACHE_BYTES) size = CACHE_BYTES;
            cacheLen = 0;
            if (!FatUploadBlock(clusters, cacheBase, cache, size)) return 0;
            cacheLen = size;
        }
        U pos = off - cacheBase, take = cacheLen - pos;
        if (take > n) take = n;
        memcpy(out, cache + pos, take);
        off += take;
        out += take;
        n -= take;
    }
    return 1;
}

static void closeMovieFile(void)
{
    MovieClose();
    if (streaming) FatUploadClose();
    streaming = 0;
    cacheLen = 0;
}

void VideoClose(void)
{
    GpuVideoSync(0, ticksMs);
    MovieStopAudio();
    closeMovieFile();
    playing = paused = 0;
    current[0] = 0;
    message = "Open an MP4 from Files";
}

static const char *loadVideo(void)
{
    U bytes;
    if (!FatUploadBegin(current, &bytes))
        return "Cannot read MP4 file";
    if (bytes > 192u * 1024 * 1024) {
        streaming = 1;
        streamSize = bytes;
        U step = FatUploadClusterBytes();
        if (!step) return "Volume unavailable";
        U count = 1 + (bytes - 1) / step;
        clusters = VideoAlloc((Q)count * sizeof(U));
        cache = VideoAlloc(CACHE_BYTES);
        if (!clusters || !cache || !FatUploadIndex(clusters, count))
            return "Cannot index MP4 file";
        const char *error = MovieStream(bytes, readVideo);
        if (error) return error;
        return MovieNext() == 1 ? 0 : "Cannot decode first frame";
    }
    B *file = VideoAlloc(bytes);
    int ok = file && FatUploadRead(file, bytes) == (int)bytes;
    FatUploadClose();
    if (!ok)
        return "MP4 read or memory error";
    const char *why = MovieOpen(file, bytes);
    if (why)
        return why;
    return MovieNext() == 1 ? 0 : "Cannot decode first frame";
}

void VideoStart(void)
{
    if (!pending[0])
        return;
    VideoClose();
    memcpy(current, pending, sizeof current);
    pending[0] = 0;
    memset(&stats, 0, sizeof stats);
    const char *why = loadVideo();
    if (why) {
        closeMovieFile();
        message = why;
        return;
    }
    GpuVideoSync(1, ticksMs);
    MoviePrepare();
    message = movie.audioBytes          ? (MovieAudio(movie.mp3, movie.audioBytes)
                                               ? (movie.mp3[0] == 65 ? "H264 + AAC" : "H264 + MP3")
                                               : "Audio unavailable")
              : movie.audioType == 0x40 ? "AAC unsupported - video only"
                                        : "Video only";
    stats.width = movie.width;
    stats.height = movie.height;
    stats.frames = 1;
    origin = __rdtsc();
    playing = 1;
}

static int frameDue(void)
{
    if (!playing || paused)
        return 0;
    Q now = __rdtsc();
    int audio = MovieElapsed();
    if (audio >= 0) {
        origin = now - (Q)audio * ticksMs;
        stats.audioClock = 1;
        stats.elapsed = (U)audio;
    } else {
        stats.elapsed = (U)((now - origin) / ticksMs);
    }
    return stats.elapsed >= movie.ms;
}

int VideoWake(void)
{
    return playing && !paused && (MovieCanPrepare() || frameDue());
}

int VideoTick(void)
{
    if (!playing || paused)
        return 0;
    /* Use idle time between presentations. Never publish a frame early. */
    if (!frameDue()) {
        if (!MovieCanPrepare())
            return 0;
        MoviePrepare();
        if (!frameDue())
            return 0;
    }
    for (int j = 0; j < 3 && frameDue(); j++) {
        U deadline = movie.ms;
        int r = MovieNext();
        if (r > 0) {
            stats.frames = movie.index;
            /* Count time spent decoding as well as scheduler lateness. */
            (void)frameDue();
            /* If more than half this frame is already spent, keep a cheaper
             * sampling mode for a short interval instead of oscillating. */
            if (stats.elapsed > deadline && movie.ms > deadline &&
                stats.elapsed - deadline >= (movie.ms - deadline) / 2)
                stats.fastUntil = movie.index + 12;
            if (stats.elapsed > deadline && stats.elapsed - deadline > stats.maxLate)
                stats.maxLate = stats.elapsed - deadline;
        }
        if (r <= 0) {
            playing = 0;
            GpuVideoSync(0, ticksMs);
            MovieStopAudio();
            if (r < 0) {
                closeMovieFile();
                message = "Video decoding failed";
            } else
                message = "Ended - Space to replay";
            break;
        }
    }
    return 1;
}

void VideoEvent(Window *w, WmEvent e)
{
    if (!((e.type == WM_KEY && (e.detail & 255) == 57) ||
          (e.type == WM_DOWN && (e.detail & 1) && e.y >= w->box.h - 46 * w->scale)))
        return;
    if (!playing) {
        if (current[0])
            VideoQueue(current);
        return;
    }
    if (!paused) {
        pauseAt = __rdtsc();
        paused = 1;
        GpuVideoSync(0, ticksMs);
        MoviePauseAudio(1);
    } else {
        origin += __rdtsc() - pauseAt;
        paused = 0;
        GpuVideoSync(1, ticksMs);
        MoviePauseAudio(0);
    }
}

/* Center-aligned YUV420 resampler. Workers only write disjoint output rows. */
typedef struct {
    U a, b, t;
} Tap;

static struct {
    Tap luma[4096], chroma[4096];
    const Framebuffer *f;
    U w, h, x, y, srcX, srcW, srcPitch;
    YuvMatrix color;
    U nearest[4096], fast;
    volatile long next;
} view;

static Tap tap(U i, U out, U left, U span, U limit, U div)
{
    Q p = ((Q)left * 256 + ((2ULL * i + 1) * span * 128) / out) / div;
    U lo = left / div, hi = (left + span - 1) / div;
    if (hi >= limit)
        hi = limit - 1;
    if (p <= lo * 256 + 128)
        return (Tap){lo, lo, 0};
    U q = (U)p - 128, a = q >> 8;
    if (a >= hi)
        return (Tap){hi, hi, 0};
    return (Tap){a, a + 1, q & 255};
}

static __forceinline int pixel(const B *p, const B *q, Tap x, U t)
{
    U a = p[x.a] * (256 - x.t) + p[x.b] * x.t, b = q[x.a] * (256 - x.t) + q[x.b] * x.t;
    return (int)((a * (256 - t) + b * t + 32768) >> 16);
}

static void drawRows(U cpu)
{
    (void)cpu;
    const Framebuffer *f = view.f;
    U stride = movie.pitch, area = stride * movie.lines, cs = stride / 2;
    const B *base = movie.yuv, *u = base + area, *v = u + area / 4;
    for (;;) {
        U start = (U)_InterlockedExchangeAdd(&view.next, 12);
        if (start >= view.h)
            return;
        for (U j = start; j < start + 12 && j < view.h; j++) {
            Tap y = tap(j, view.h, movie.y, movie.height, movie.lines, 1);
            Tap c = tap(j, view.h, movie.y, movie.height, movie.lines / 2, 2);
            volatile U *dst = f->pixels + (view.y + j) * f->stride + view.x;
            if (view.fast) {
                U row = y.t < 128 ? y.a : y.b;
                const B *yp = base + row * stride, *up = u + (row / 2) * cs,
                        *vp = v + (row / 2) * cs;
                for (U i = 0; i < view.w; i++) {
                    U x = view.nearest[i];
                    U rgb = yuvRgb(&view.color, yp[x], up[x / 2], vp[x / 2]);
                    dst[i] = f->redMask == 0xff0000 && f->blueMask == 255 ? rgb : GfxRGB(f, rgb);
                }
                continue;
            }
            for (U i = 0; i < view.w; i++) {
                int l = pixel(base + y.a * stride, base + y.b * stride, view.luma[i], y.t);
                int a = pixel(u + c.a * cs, u + c.b * cs, view.chroma[i], c.t);
                int b = pixel(v + c.a * cs, v + c.b * cs, view.chroma[i], c.t);
                U rgb = yuvRgb(&view.color, l, a, b);
                dst[i] = f->redMask == 0xff0000 && f->blueMask == 255 ? rgb : GfxRGB(f, rgb);
            }
        }
    }
}

static void render(const Framebuffer *f, int h)
{
    U w = f->width, dh = (U)h;
    if ((Q)w * movie.height > (Q)dh * movie.width)
        w = dh * movie.width / movie.height;
    else
        dh = w * movie.height / movie.width;
    if (w > 4096) {
        dh = dh * 4096 / w;
        w = 4096;
    }
    if (!w || !dh) {
        GfxFill(f, 0, 0, f->width, h, GfxRGB(f, 0x071322));
        return;
    }
    view.f = f;
    int refresh = w != view.w || view.srcX != movie.x || view.srcW != movie.width ||
                  view.srcPitch != movie.pitch;
    view.srcX = movie.x;
    view.srcW = movie.width;
    view.srcPitch = movie.pitch;
    view.color = yuvMatrix(movie.matrix, movie.fullRange, movie.height);
    view.fast = playing && !paused && movie.index < stats.fastUntil && w <= movie.width &&
                dh <= movie.height;
    view.w = w;
    view.h = dh;
    view.x = (f->width - w) / 2;
    view.y = ((U)h - dh) / 2;
    U black = GfxRGB(f, 0x071322);
    /* Only clear the letterbox. The resampler overwrites the viewport. */
    if (view.y)
        GfxFill(f, 0, 0, f->width, view.y, black);
    if (view.y + dh < (U)h)
        GfxFill(f, 0, view.y + dh, f->width, h - view.y - dh, black);
    if (view.x)
        GfxFill(f, 0, view.y, view.x, dh, black);
    if (view.x + w < f->width)
        GfxFill(f, view.x + w, view.y, f->width - view.x - w, dh, black);
    if (refresh)
        for (U i = 0; i < w; i++) {
            view.luma[i] = tap(i, w, movie.x, movie.width, movie.pitch, 1);
            view.nearest[i] = view.luma[i].t < 128 ? view.luma[i].a : view.luma[i].b;
            view.chroma[i] = tap(i, w, movie.x, movie.width, movie.pitch / 2, 2);
        }
    view.next = 0;
    U ids[3], n = 0;
    while (n < 3 && n + 1 < SmpCount() && w * dh >= 120000) {
        U id = SmpSubmit(drawRows);
        if (!id)
            break;
        ids[n++] = id;
    }
    drawRows(0);
    while (n) {
        --n;
        while (!SmpDone(ids[n]))
            _mm_pause();
    }
}

static void timeText(char *p, U ms)
{
    U sec = ms / 1000;
    p[0] = (char)('0' + sec / 600 % 10);
    p[1] = (char)('0' + sec / 60 % 10);
    p[3] = (char)('0' + sec / 10 % 6);
    p[4] = (char)('0' + sec % 10);
}

void VideoPaint(Window *w, const Framebuffer *f)
{
    int s = w->scale, width = (int)f->width, h = (int)f->height - 24 * s;
    if (!movie.yuv || h < 1)
        GfxFill(f, 0, 0, width, f->height, GfxRGB(f, 0x071322));
    if (h < 1)
        return;
    if (movie.yuv) {
        render(f, h);
        if (movie.index != stats.lastPaint) {
            stats.lastPaint = movie.index;
            stats.painted++;
            stats.fastPaints += view.fast;
        }
    }
    FontStyle style = {(U)s, GfxRGB(f, 0xd9ebfb), 0, 0};
    if (!movie.yuv) {
        FontText(f, 7 * s, h / 2, message, (U)width / (6 * s), style);
        return;
    }
    GfxFill(f, 0, h, width, 24 * s, GfxRGB(f, 0x152b40));
    U ms = stats.elapsed > movie.totalMs ? movie.totalMs : stats.elapsed;
    GfxFill(f, 0, h, (int)((Q)width * ms / movie.totalMs), 3 * s, GfxRGB(f, 0x65ead1));
    FontText(f, 5 * s, h + 10 * s, !playing ? "Replay" : paused ? "Play" : "Pause", 6, style);
    char buf[] = "00:00 / 00:00";
    timeText(buf, ms);
    timeText(buf + 8, movie.totalMs);
    FontText(f, 53 * s, h + 10 * s, buf, 13, style);
    if (width > 172 * s)
        FontText(f, 144 * s, h + 10 * s, movie.hardware ? "VCS0" : "CPU", 4, style);
    if (width > 184 * s)
        FontText(f, 178 * s, h + 10 * s, paused ? "Paused" : message,
                 (U)(width - 182 * s) / (6 * s), style);
}

