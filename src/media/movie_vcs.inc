/* The MP4 sample index is in decode order. The player consumes display order.
 * Sort once at open time; offsets and durations stay attached to each sample. */
typedef struct {
    U decode, pts, dur, endMs;
} Presentation;

static Presentation *order;

static struct {
    AvcConfig cfg;
    AvcDpb dpb;
    U active, next, pending[AVC_SLOTS], compared, lastIdr, shown;
    B *pixels;
} hw;

static void endHardware(void)
{
    if (hw.active)
        VcsStop();
    memset(&hw, 0, sizeof hw);
    order = NULL;
}

static int earlier(Presentation a, Presentation b)
{
    return a.pts == b.pts ? a.decode < b.decode : a.pts < b.pts;
}

static void sink(U i, U n)
{
    Presentation v = order[i];
    while (2 * i + 1 < n) {
        U j = 2 * i + 1;
        if (j + 1 < n && earlier(order[j], order[j + 1]))
            j++;
        if (!earlier(v, order[j]))
            break;
        order[i] = order[j];
        i = j;
    }
    order[i] = v;
}

static int timeline(MP4D_track_t *t)
{
    U n = movie.samples;
    if (!t->duration || !t->timestamp || n > t->timestamp_count)
        return 0;
    order = VideoAlloc(n * sizeof *order);
    if (!order)
        return 0;
    int sorted = 1;
    for (U i = 0; i < n; i++) {
        U pts = t->comp_timestamp && i < t->comp_timestamp_count ? t->comp_timestamp[i]
                                                                 : t->timestamp[i];
        order[i] = (Presentation){i, pts, t->duration[i], 0};
        if (i && pts < order[i - 1].pts)
            sorted = 0;
    }
    if (!sorted) {
        for (U i = n / 2; i; i--)
            sink(i - 1, n);
        for (U i = n - 1; i; i--) {
            Presentation p = order[0];
            order[0] = order[i];
            order[i] = p;
            sink(0, i);
        }
    }
    for (U i = 0; i < n; i++) {
        Q stop = i + 1 < n ? order[i + 1].pts : (Q)order[i].pts + order[i].dur;
        Q ms = (stop - order[0].pts) * 1000 / t->timescale;
        if (ms > 86400000)
            return 0;
        order[i].endMs = (U)ms;
    }
    movie.totalMs = order[n - 1].endMs;
    return movie.totalMs != 0;
}

static int parseSample(U i, AvcDpb *dp, AvcJob *s, U held)
{
    U off, n, pts, dur;
    if (!sample(stream, i, &off, &n, &pts, &dur)) return 0;
    B *data = videoData(off, n);
    return data && AvcPicture(&hw.cfg, dp, s, data, n, lengthBytes, held);
}

static void startHardware(MP4D_track_t *t)
{
    int request = VcsRequested();
    int ns = 0, np = 0;
    const B *s = MP4D_read_sps(&demux, stream, 0, &ns);
    const B *p = MP4D_read_pps(&demux, stream, 0, &np);
    if (ns < 1 || np < 1 || !AvcParameters(&hw.cfg, s, (U)ns, p, (U)np))
        return;
    AvcConfig *c = &hw.cfg;
    movie.fullRange = c->fullRange;
    movie.matrix = c->matrix;
    if (!request || movie.samples < 3 || c->width != t->SampleDescription.video.width ||
        c->height != t->SampleDescription.video.height || MP4D_read_sps(&demux, stream, 1, &ns) ||
        MP4D_read_pps(&demux, stream, 1, &np))
        return;

    /* Reject unsupported headers, reorder depth or long recovery intervals
     * before acquiring the engine. Never feed an unchecked length to DMA. */
    AvcDpb dp = {0};
    U cursor = 0, keys[AVC_SLOTS] = {0}, last = 0;
    for (U i = 0; i < movie.samples; i++) {
        AvcJob slice;
        U held = 0;
        for (U k = 0; k < AVC_SLOTS; k++)
            if (keys[k])
                held |= 1u << k;
        if (!parseSample(i, &dp, &slice, held))
            return;
        if (slice.part[0].idr) {
            if (cursor != i || order[i].decode != i)
                return;
            last = i;
        }
        if (i - last > 240)
            return;
        keys[slice.part[0].slot] = i + 1;
        while (cursor < movie.samples && order[cursor].decode <= i) {
            U k = 0;
            while (k < AVC_SLOTS && keys[k] != order[cursor].decode + 1)
                k++;
            if (k == AVC_SLOTS)
                return;
            keys[k] = 0;
            cursor++;
        }
    }
    if (cursor != movie.samples)
        return;
    hw.pixels = VideoAlloc(c->width * c->height * 3 / 2);
    if (!hw.pixels) {
        VcsResult("CPU / VIDEO MEMORY", 0);
        return;
    }
    hw.active = VcsStart(c);
    if (!hw.active) {
        VideoFree(hw.pixels);
        hw.pixels = NULL;
    }
}

static int hardwarePicture(U target)
{
    U want = order[target].decode + 1;
    for (;;) {
        U held = 0;
        for (U k = 0; k < AVC_SLOTS; k++) {
            if (hw.pending[k] == want) {
                hw.pending[k] = 0;
                return VcsRead(&hw.cfg, k, hw.pixels);
            }
            if (hw.pending[k])
                held |= 1u << k;
        }
        AvcJob s;
        if (hw.next >= movie.samples || !parseSample(hw.next, &hw.dpb, &s, held))
            return 0;
        if (s.part[0].idr)
            hw.lastIdr = hw.next;
        if (!VcsSubmit(&hw.cfg, &s))
            return 0;
        hw.pending[s.part[0].slot] = ++hw.next;
    }
}

static int samePixels(void)
{
    U w = hw.cfg.width, h = hw.cfg.height;
    if (!movie.yuv || movie.width != w || movie.height != h)
        return 0;
    const B *cpu = movie.yuv, *gpu = hw.pixels;
    for (U plane = 0; plane < 3; plane++) {
        U shift = plane != 0, pitch = movie.pitch >> shift;
        const B *row = cpu + (movie.y >> shift) * pitch + (movie.x >> shift);
        for (U y = 0; y < (h >> shift); y++, row += pitch, gpu += w >> shift)
            if (memcmp(row, gpu, w >> shift))
                return 0;
        cpu += pitch * (movie.lines >> shift);
    }
    return 1;
}
