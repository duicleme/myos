/* MyOS - single bounded in-memory ISO BMFF demuxer and AVC decoder. */
#include "movie.h"
#include "avc_vld.h"
#include "physical_memory.h"
#include "avc/h264bsd_decoder.h"
#include "avc/port.h"

static char *dupText(const char *s)
{
    size_t n = strlen(s) + 1;
    char *p = VideoAlloc(n);
    if (p)
        memcpy(p, s, n);
    return p;
}

static void *findByte(const void *data, int c, size_t n)
{
    const volatile unsigned char *p = data;
    for (size_t i = 0; i < n; i++)
        if (p[i] == (unsigned char)c)
            return (void *)(p + i);
    return NULL;
}

#define memchr findByte
#define strdup dupText
#define MINIMP4_IMPLEMENTATION
#include "avc/minimp4.h"
typedef unsigned U;
typedef unsigned long long Q;
typedef unsigned char B;
#define MAX_PAGES (384u * 256)

typedef struct {
    void *p;
    U pages, size;
} Block;

static Block heap[1024];
static U pages;

U MovieMemory(void)
{
    return pages;
}

void *VideoAlloc(Q n)
{
    if (!n)
        n = 1;
    if (n > 256ULL * 1024 * 1024)
        return NULL;
    U cnt = (U)((n + 4095) / 4096);
    if (cnt > MAX_PAGES - pages)
        return NULL;
    for (U i = 0; i < 1024; i++)
        if (!heap[i].p) {
            void *p = (void *)AllocatePageRun(cnt);
            if (!p)
                return NULL;
            heap[i] = (Block){p, cnt, (U)n};
            pages += cnt;
            memset(p, 0, cnt * 4096ULL);
            return p;
        }
    return NULL;
}

void VideoFree(void *p)
{
    if (!p)
        return;
    for (U i = 0; i < 1024; i++)
        if (heap[i].p == p) {
            pages -= heap[i].pages;
            for (U j = 0; j < heap[i].pages; j++)
                FreePhysicalPage((Q)p + 4096ULL * j);
            heap[i].p = NULL;
            return;
        }
}

void *VideoResize(void *p, Q n)
{
    if (!p)
        return VideoAlloc(n);
    for (U i = 0; i < 1024; i++)
        if (heap[i].p == p) {
            if (n <= 4096ULL * heap[i].pages) {
                heap[i].size = (U)n;
                return p;
            }
            void *q = VideoAlloc(n);
            if (q) {
                memcpy(q, p, heap[i].size);
                VideoFree(p);
            }
            return q;
        }
    return NULL;
}

Movie movie;
/* Only the foreground player calls these functions. Keep the current display
 * buffer stable across pause, window damage and resize during read-ahead. */
static Movie prepared;
static B *sparePixels;
static int preparedResult, noSpare;
static MP4D_demux_t demux;
static storage_t decoder;
static U stream, sizeBytes, lengthBytes;
static B *source, *scratch, *softwarePixels;
static int ready, opened, advanced;
static U inputIndex, prefix;
static void endHardware(void);
int AvBegin(void);
void AvEnd(void);
int AvFrame(B *, int, B *, U, U);

static int (*fetch)(U, B *, U);
static B *packetData;

static B *videoData(U off, U n)
{
    if (source) return source + off;
    return n <= 4194304 && fetch(off, packetData, n) ? packetData : NULL;
}

static int readAt(int64_t off, void *dst, size_t n, void *token)
{
    (void)token;
    if (off < 0 || (Q)off > sizeBytes || n > sizeBytes - (Q)off)
        return 1;
    if (n && fetch) return !fetch((U)off, dst, (U)n);
    if (n)
        memcpy(dst, source + off, n);
    return 0;
}

void MovieClose(void)
{
    endHardware();
    preparedResult = noSpare = 0;
    sparePixels = NULL;
    memset(&prepared, 0, sizeof prepared);
    if (advanced)
        AvEnd();
    advanced = 0;
    inputIndex = prefix = 0;
    if (ready)
        h264bsdShutdown(&decoder);
    if (opened)
        MP4D_close(&demux);
    for (U i = 0; i < 1024; i++)
        if (heap[i].p)
            VideoFree(heap[i].p);
    ready = opened = 0;
    fetch = NULL;
    packetData = NULL;
    source = scratch = softwarePixels = 0;
    memset(&movie, 0, sizeof movie);
    memset(&demux, 0, sizeof demux);
    memset(&decoder, 0, sizeof decoder);
}

static int nal(const B *p, U n)
{
    if (!n || n > 4 * 1024 * 1024 || (*p & 128))
        return 0;
    U type = *p & 31;
    if (type == 6 || type == 9 || type == 12)
        return 1;
    if (type == 7 && (n < 4 || p[1] != 66))
        return 0;
    if (type != 1 && type != 5 && type != 7 && type != 8)
        return 1;
    memcpy(scratch, p, n);
    memset(scratch + n, 0, 64);
    for (int k = 0; k < 4; k++) {
        U used = 0, r = h264bsdDecode(&decoder, scratch, n, movie.index, &used);
        if (r >= H264BSD_ERROR)
            return 0;
        if (r == H264BSD_HDRS_RDY) {
            U w = h264bsdPicWidth(&decoder), h = h264bsdPicHeight(&decoder);
            if (!w || !h || w > 120 || h > 68)
                return 0;
            movie.pitch = w * 16;
            movie.lines = h * 16;
            U crop, x, y, cw, ch;
            h264bsdCroppingParams(&decoder, &crop, &x, &cw, &y, &ch);
            if (crop && x < movie.pitch && y < movie.lines && cw && ch && cw <= movie.pitch - x &&
                ch <= movie.lines - y) {
                movie.width = cw;
                movie.height = ch;
                movie.x = x;
                movie.y = y;
            } else {
                movie.width = movie.pitch;
                movie.height = movie.lines;
                movie.x = movie.y = 0;
            }
        }
        if (r == H264BSD_PIC_RDY) {
            U id, key, bad;
            B *pic = h264bsdNextOutputPicture(&decoder, &id, &key, &bad);
            if (pic)
                movie.yuv = pic;
        }
        if (used)
            return used == n;
    }
    return 0;
}

static int sample(U tr, U i, U *off, U *n, U *pts, U *dur)
{
    U dts;
    int sync;
    Q pos = MP4D_frame_offset(&demux, tr, i, n, &dts, pts, dur, &sync);
    if (!*n || pos > sizeBytes || *n > sizeBytes - pos)
        return 0;
    *off = (U)pos;
    return 1;
}

static void audio(U tr)
{
    MP4D_track_t *t = &demux.track[tr];
    U count = t->sample_count;
    movie.audioType = t->object_type_indication;
    if (!count || count > 1000000)
        return;
    int aac = t->object_type_indication == 0x40 && t->dsi && t->dsi_bytes >= 2;
    U conf = aac ? (t->dsi[0] << 8) | t->dsi[1] : 0;
    U ch = (conf >> 3) & 15, hz = (conf >> 7) & 15;
    if (aac && ((conf >> 11) != 2 || (ch != 1 && ch != 2) || (hz != 3 && hz != 4) || (conf & 7)))
        return;
    U len = 0;
    for (U pass = 0; pass < 2; pass++) {
        U at = aac ? 4 : 0;
        if (pass && aac) {
            movie.mp3[0] = 'A';
            movie.mp3[1] = 'C';
            movie.mp3[2] = (B)hz;
            movie.mp3[3] = (B)ch;
        }
        for (U i = 0; i < count; i++) {
            U off, n, pts, dur;
            if (!sample(tr, i, &off, &n, &pts, &dur) || n > 128 * 1024 * 1024 - at)
                return;
            if (aac) {
                if (n > 8192 || n + 2 > 128 * 1024 * 1024 - at)
                    return;
                if (pass) {
                    movie.mp3[at] = (B)n;
                    movie.mp3[at + 1] = (B)(n >> 8);
                }
                at += 2;
            } else if (!i) {
                B head[2];
                if (n < 4 || readAt(off, head, 2, NULL) || head[0] != 255 || (head[1] & 0xfe) != 0xfa)
                    return;
            }
            if (pass) {
                if (at + n > len)
                    return;
                if (readAt(off, movie.mp3 + at, n, NULL)) return;
            }
            at += n;
        }
        if (!pass) {
            len = at;
            movie.mp3 = VideoAlloc(len);
            if (!movie.mp3)
                return;
        } else
            movie.audioBytes = at;
    }
}

static const char *softwareStart(void)
{
    MP4D_track_t *t = demux.track + stream;
    U profile = t->CodecDescription.avc1.AVCProfileIndication;
    prefix = 0;
    if (profile != 66) {
        U w = t->SampleDescription.video.width, h = t->SampleDescription.video.height;
        if (!w || !h || w > 1920 || h > 1088 || ((w | h) & 1))
            return "BAD AVC DIMENSIONS";
        movie.width = movie.pitch = w;
        movie.height = movie.lines = h;
        if (!softwarePixels)
            softwarePixels = VideoAlloc(w * h * 3 / 2);
        movie.yuv = softwarePixels;
        advanced = 1;
        if (!movie.yuv || !AvBegin())
            return "NO AVC DECODER MEMORY";
        for (int k = 0; k < 2; k++)
            for (int j = 0; j < 32; j++) {
                int bytes = 0;
                const B *p = k ? MP4D_read_pps(&demux, stream, j, &bytes)
                               : MP4D_read_sps(&demux, stream, j, &bytes);
                if (!p) {
                    if (!j)
                        return "MISSING AVC PARAMETERS";
                    break;
                }
                if (bytes <= 0 || bytes > 65535 || prefix + 4 + bytes > 4194304)
                    return "BAD AVC PARAMETERS";
                memcpy(scratch + prefix, "\0\0\0\1", 4);
                prefix += 4;
                memcpy(scratch + prefix, p, bytes);
                prefix += bytes;
            }
    } else {
        if (h264bsdInit(&decoder, 1))
            return "NO VIDEO RAM";
        ready = 1;
        for (int k = 0; k < 2; k++) {
            int bytes = 0;
            const B *p = k ? MP4D_read_pps(&demux, stream, 0, &bytes)
                           : MP4D_read_sps(&demux, stream, 0, &bytes);
            if (!p || bytes <= 0 || !nal(p, (U)bytes))
                return "INVALID AVC PARAMETERS";
        }
    }
    return NULL;
}

#include "movie_vcs.inc"

const char *MovieOpen(B *file, U size)
{
    if (!file || size < 16 || size > 192u * 1024 * 1024)
        return "MP4 SIZE LIMIT 192 MIB";
    source = file;
    return MovieStream(size, NULL);
}

const char *MovieStream(U size, int (*reader)(U, B *, U))
{
    if (size < 16 || (!reader && !source)) return "INVALID MP4";
    fetch = reader;
    if (reader) {
        source = NULL;
        packetData = VideoAlloc(4194304);
        if (!packetData) return "NO VIDEO RAM";
    }
    sizeBytes = size;
    if (!MP4D_open(&demux, readAt, 0, size))
        return "INVALID MP4";
    opened = 1;
    stream = demux.track_count;
    for (U j = 0; j < demux.track_count; j++) {
        MP4D_track_t *t = demux.track + j;
        if (t->handler_type == MP4D_HANDLER_TYPE_VIDE && t->object_type_indication == 0x21) {
            stream = j;
            break;
        }
    }
    if (stream == demux.track_count)
        return "NEED H264 AVC VIDEO";
    MP4D_track_t *t = &demux.track[stream];
    U profile = t->CodecDescription.avc1.AVCProfileIndication;
    if (profile != 66 && profile != 77 && profile != 100)
        return "NEED 8 BIT H264 BASELINE MAIN HIGH";
    if (!t->timescale || !t->sample_count || t->sample_count > 1000000)
        return "BAD MP4 INDEX";
    lengthBytes = 1 + t->CodecDescription.avc1.lengthSizeMinusOne;
    movie.samples = t->sample_count;
    if (lengthBytes > 4)
        return "BAD NAL LENGTH";
    scratch = VideoAlloc(4 * 1024 * 1024 + 64);
    if (!scratch)
        return "NO VIDEO RAM";
    const char *problem = softwareStart();
    if (problem)
        return problem;
    if (!timeline(t))
        return "BAD VIDEO TIMESTAMPS";
    startHardware(t);
    for (U j = 0; j < demux.track_count; j++)
        if (demux.track[j].handler_type == MP4D_HANDLER_TYPE_SOUN) {
            audio(j);
            break;
        }
    return NULL;
}

static int softwareNext(void)
{
    if (movie.index >= movie.samples)
        return 0;
    U off, n, pts, dur;
    if (advanced) {
        for (U tries = 0; tries < 32; tries++) {
            U used = prefix;
            prefix = 0;
            if (inputIndex < movie.samples) {
                if (!sample(stream, inputIndex++, &off, &n, &pts, &dur))
                    return -1;
                B *p = videoData(off, n);
                if (!p) return -1;
                while (n) {
                    if (n < lengthBytes)
                        return -1;
                    U z = 0;
                    for (U i = 0; i < lengthBytes; i++)
                        z = (z << 8) | *p++;
                    n -= lengthBytes;
                    if (!z || z > n || used > 4194300 || z > 4194300 - used)
                        return -1;
                    memcpy(scratch + used, "\0\0\0\1", 4);
                    used += 4;
                    memcpy(scratch + used, p, z);
                    used += z;
                    n -= z;
                    p += z;
                }
            }
            memset(scratch + used, 0, 64);
            int r = AvFrame(scratch, (int)used, movie.yuv, movie.width, movie.height);
            if (r < 0 || (!used && !r))
                return -1;
            if (r) {
                movie.index++;
                return 1;
            }
        }
        return -1;
    }
    if (!sample(stream, movie.index, &off, &n, &pts, &dur))
        return -1;
    B *p = videoData(off, n);
                if (!p) return -1;
    while (n) {
        if (n < lengthBytes)
            return -1;
        U sz = 0;
        for (U j = 0; j < lengthBytes; j++)
            sz = sz * 256 + *p++;
        n -= lengthBytes;
        if (sz > n || !nal(p, sz))
            return -1;
        n -= sz;
        p += sz;
    }
    movie.index++;

    return movie.yuv && movie.width && movie.height ? 1 : -1;
}

/* Recover codec references from the last IDR without reopening the MP4 or
 * disturbing the audio worker's input buffer. */
static int recover(U target)
{
    if (advanced)
        AvEnd();
    if (ready)
        h264bsdShutdown(&decoder);
    memset(&decoder, 0, sizeof decoder);
    ready = advanced = 0;
    movie.yuv = NULL;
    movie.index = inputIndex = hw.lastIdr;
    if (softwareStart())
        return -1;
    while (movie.index <= target)
        if (softwareNext() != 1)
            return -1;
    return 1;
}

static int decodeNext(void)
{
    U target = movie.index;
    if (target >= movie.samples) {
        if (hw.active) {
            VcsStop();
            hw.active = 0;
        }
        return 0;
    }
    if (!hw.active) {
        if (softwareNext() != 1)
            return -1;
    } else {
        int check = hw.compared < 3;
        if (check && softwareNext() != 1)
            return -1;
        int ok = hardwarePicture(target);
        if (!ok || (check && !samePixels())) {
            if (ok)
                VcsResult("CPU / PIXEL MISMATCH", hw.shown);
            VcsStop();
            movie.hardware = hw.active = 0;
            if (!check && recover(target) != 1)
                return -1;
        } else {
            if (check)
                hw.compared++;
            if (hw.compared >= 3) {
                movie.hardware = 1;
                movie.x = movie.y = 0;
                movie.width = movie.pitch = hw.cfg.width;
                movie.height = movie.lines = hw.cfg.height;
                movie.yuv = hw.pixels;
                movie.index = target + 1;
                VcsResult("VCS0 / VERIFIED AVC", ++hw.shown);
            }
        }
    }
    movie.ms = order[target].endMs;
    return 1;
}

int MovieCanPrepare(void)
{
    /* Baseline h264bsd owns its output pages. Only use independently
     * addressable planar buffers from the Main/High decoder here. */
    return advanced && !noSpare && !preparedResult && movie.index && movie.index < movie.samples;
}

void MoviePrepare(void)
{
    if (!MovieCanPrepare())
        return;
    if (!sparePixels)
        sparePixels = VideoAlloc(movie.width * movie.height * 3 / 2);
    if (!sparePixels) {
        noSpare = 1;
        return;
    }
    Movie front = movie;
    /* Both recovery and the active decoder must avoid the displayed frame.
     * During the startup comparison the VCS verification buffer stays private. */
    movie.yuv = softwarePixels = sparePixels;
    if (movie.hardware)
        hw.pixels = sparePixels;
    preparedResult = decodeNext();
    prepared = movie;
    sparePixels = front.yuv;
    movie = front;
}

int MovieNext(void)
{
    if (!preparedResult)
        return decodeNext();
    int result = preparedResult;
    preparedResult = 0;
    if (result == 1)
        movie = prepared;
    return result;
}
