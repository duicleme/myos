/* VCS0 and BCS0 share the verified 64 KiB firmware scratch window.
 * Only one engine may own it. Video surfaces are private PMM allocations.
 * Never reset the display, GT, or a context owned by somebody else. */
#include "avc_vld.h"
#define VCS_BASE 0x12000u
#define VCS_WAKE ENG(0x1270)
#define VCS_ACK ENG(0x4d88)
#define VCS_RING (ARENA + 8 * 4096)
#define VCS_HWS (ARENA + 9 * 4096)
#define VCS_DONE (ARENA + 10 * 4096)
#define VCS_BATCH (ARENA + 11 * 4096)

typedef struct {
    Q pa;
    U pages;
} VideoRegion;

static struct {
    U active, mapped, wake, media, owned, dirty, mode, mi, serial;
    VideoRegion data, rows, picture[AVC_SLOTS], dmv[AVC_SLOTS];
} vcs;

static U videoRequest, videoFault, videoJobs, videoFences, videoShown;
static const char *videoState = "CPU / VDEC OFF";

static void vcsNote(const char *why)
{
    videoState = why;
}

int VcsRequested(void)
{
    videoJobs = videoFences = videoShown = 0;
    if (videoFault || quarantine) {
        videoState = "CPU / VCS BLOCKED UNTIL REBOOT";
        return 0;
    }
    videoState = videoRequest ? "CPU / AVC FORMAT" : "CPU / VDEC OFF";
    return (int)videoRequest;
}

void VcsResult(const char *why, U frames)
{
    if (why && !videoFault)
        videoState = why;
    videoShown = frames;
}

static int vcsCommand(const char *cmd, GpuLog log)
{
    if (eq(cmd, "VDECON") || eq(cmd, "VDECOFF")) {
        videoRequest = eq(cmd, "VDECON");
        log(videoRequest ? "VCS0 EXPERIMENTAL / NEXT MP4" : "CPU / NEXT MP4");
        return 1;
    }
    if (eq(cmd, "VDEC") || eq(cmd, "VDECSTAT")) {
        log(videoRequest ? "VDEC REQUEST ON" : "VDEC REQUEST OFF");
        log(videoState);
        number(log, "VCS SUBMITTED ", videoJobs, 0);
        number(log, "VCS FENCES ", videoFences, 0);
        number(log, "VCS OUTPUT FRAMES ", videoShown, 0);
        if (videoFault || quarantine)
            log("VCS DISABLED UNTIL REBOOT");
        return 1;
    }
    if ((vcs.active || quarantine) &&
        (((cmd[0] | 32) == 'g' && (cmd[1] | 32) == 'p' && (cmd[2] | 32) == 'u') ||
         ((cmd[0] | 32) == 'b' && (cmd[1] | 32) == 'l' && (cmd[2] | 32) == 't'))) {
        log("VCS RESERVATION / GPU COMMAND BLOCKED");
        return 1;
    }
    return 0;
}

static void cacheRange(Q p, U n)
{
    for (U i = 0; i < n; i += 64)
        _mm_clflush((const void *)(p + i));
    _mm_mfence();
}

static int vcsAlloc(VideoRegion *reg, U va, U bytes)
{
    reg->pages = (bytes + 4095) / 4096;
    reg->pa = AllocatePageRun(reg->pages);
    if (!reg->pa || !mapGpu(va, reg->pa, reg->pages))
        return 0;
    memset((void *)reg->pa, 0, 4096ULL * reg->pages);
    cacheRange(reg->pa, 4096 * reg->pages);
    return 1;
}

static void vcsFree(VideoRegion *r)
{
    if (r->pa)
        while (r->pages)
            FreePhysicalPage(r->pa + 4096ULL * (--r->pages));
}

static int vcsRetire(void)
{
    if (RESET)
        return 0;
    ENG(0xd0) = 0x10001;
    int ok = pollReg(&ENG(0xd0), 2, 2, 150000000ULL);
    if (ok) {
        RESET = 1u << 2; /* GEN6_GRDOM_MEDIA, VCS0 only */
        ok = pollReg(&RESET, 4, 0, 300000000ULL);
    }
    ENG(0xd0) = 0x10000;
    if (!ok || !pollReg(&ENG(0x9c), 512, 512, 150000000ULL))
        return 0;
    ENG(0x80) = 0;
    ENG(0x29c) = 0x88000000u | (vcs.mode & 0x8800);
    ENG(0x9c) = 0x01000000u | (vcs.mi & 256);
    return !ENG(0x80) && !(ENG(0x3c) & 1) && !(ENG(0x234) & 0x6001c);
}

void VcsStop(void)
{
    if (!vcs.active)
        return;
    if (vcs.owned && !vcsRetire()) {
        quarantine = videoFault = 1;
        videoState = "CPU / VCS NOT RETIRED - PAGES PINNED";
    }
    if (vcs.media) {
        VCS_WAKE = 0x10000;
        pollReg(&VCS_ACK, 1, 0, 150000000ULL);
    }
    if (vcs.wake) {
        WAKE = 0x10000;
        pollReg(&ACK, 1, 0, 150000000ULL);
    }
    while (vcs.mapped)
        UnmapPage(ENGINE_VA + 4096ULL * (--vcs.mapped));
    vcs.active = 0;
    if (quarantine)
        return;
    while (ntables)
        FreePhysicalPage(tables[--ntables]);
    if (rootPage)
        FreePhysicalPage(rootPage);
    rootPage = 0;
    vcsFree(&vcs.data);
    vcsFree(&vcs.rows);
    for (U i = 0; i < AVC_SLOTS; i++) {
        vcsFree(vcs.picture + i);
        vcsFree(vcs.dmv + i);
    }
    if (!vcs.dirty) {
        while (backupPages)
            FreePhysicalPage(backup + 4096ULL * (--backupPages));
        backup = 0;
    }
    unbind();
    memset(&vcs, 0, sizeof vcs);
}

static int vcsFail(const char *why)
{
    videoState = why;
    if (vcs.owned)
        videoFault = 1;
    VcsStop();
    return 0;
}

int VcsStart(const AvcConfig *c)
{
    if (!c || !c->mbw || !c->mbh || c->mbw > 120 || c->mbh > 68 || !c->width || !c->height ||
        c->width > 16 * c->mbw || c->height > 16 * c->mbh || ((c->width | c->height) & 1))
        return 0;
    if (!videoRequest || videoFault || quarantine || vcs.active || !screen)
        return 0;
    if (enabled || stuck || planeMem || holding || rootPage || usedPages || ptPages || ntables) {
        videoState = "CPU / GRAPHICS BUSY";
        return 0;
    }
    enumerateGpu();
    if (card.vendor != 0x8086 || (card.id != 0x3e91 && card.id != 0x3e92)) {
        videoState = "CPU / NO UHD 630";
        return 0;
    }
    probeGpu();
    videoState = "CPU / NO GOP PIPE";
    if (!pipeBase || !stolenCheck(vcsNote, 2))
        return 0;
    vcs.active = 1;
    static const U offsets[] = {VCS_BASE, 0xa000, 0x130000, 0x9000, 0};
    for (; vcs.mapped < 5; vcs.mapped++)
        if (!mapRegion(ENGINE_VA + 4096ULL * vcs.mapped, mmio + offsets[vcs.mapped], 1))
            return vcsFail("CPU / VCS MMIO");
    if ((ACK | WAKE) & 1)
        return vcsFail("CPU / GT IN USE");
    WAKE = 0x10001;
    vcs.wake = 1;
    if (!pollReg(&ACK, 1, 1, 150000000ULL) || ACK == ~0u || ((VCS_ACK | VCS_WAKE) & 1))
        return vcsFail("CPU / GT WAKE");
    VCS_WAKE = 0x10001;
    vcs.media = 1;
    if (!pollReg(&VCS_ACK, 1, 1, 150000000ULL) || VCS_ACK == ~0u)
        return vcsFail("CPU / MEDIA WAKE");
    vcs.mi = ENG(0x9c);
    vcs.mode = ENG(0x29c);
    if (vcs.mi == ~0u || vcs.mode == ~0u || !(vcs.mi & 512) || (ENG(0x3c) & 1) || ENG(0x80) ||
        (ENG(0x234) & 0x6001c) || RESET || (ENG(0xd0) & 7))
        return vcsFail("CPU / VCS NOT IDLE");
    rootPage = AllocatePhysicalPage();
    if (!rootPage || rootPage >= (1ULL << 39))
        return vcsFail("CPU / VCS ROOT");
    memset((void *)rootPage, 0, 4096);
    Q base = cfgAt(0, 0, 0, 0xb0) & 0xfff00000u;
    if (!mapGpu(VCS_BATCH, base + VCS_BATCH, 1) ||
        !vcsAlloc(&vcs.data, AVC_DATA, AVC_MAX_NAL + 4096) ||
        !vcsAlloc(&vcs.rows, AVC_ROWS, 0x40000))
        return vcsFail("CPU / VCS BUFFERS");
    U bytes = AvcStride(c) * (AvcRows(c) + ((c->mbh * 8 + 31) & ~31u));
    for (U i = 0; i < AVC_SLOTS; i++)
        if (!vcsAlloc(vcs.picture + i, AVC_OUTPUT + i * AVC_TILE_BYTES, bytes) ||
            !vcsAlloc(vcs.dmv + i, AVC_MOTION + i * AVC_DMV_BYTES, c->mbw * c->mbh * 128))
            return vcsFail("CPU / VCS SURFACES");
    cacheRange(rootPage, 4096);
    for (U i = 0; i < ntables; i++)
        cacheRange(tables[i], 4096);
    for (U i = 0; i < 16 * 1024; i++)
        if (cpuPtr(ARENA)[i] != ((U *)backup)[i])
            return vcsFail("CPU / DSM CHANGED");
    vcs.dirty = 1;
    for (U i = 0; i < 16 * 1024; i++)
        cpuPtr(ARENA)[i] = 0;
    _mm_mfence();
    for (U i = 0; i < 16 * 1024; i++)
        if (cpuPtr(ARENA)[i])
            return vcsFail("CPU / DSM CLEAR");
    vcs.owned = 1;
    ENG(0x80) = VCS_HWS;
    ENG(0x29c) = 0x88008000;
    ENG(0x9c) = 0x01000000;
    if (ENG(0x80) != VCS_HWS || !(ENG(0x29c) & 0x8000))
        return vcsFail("CPU / VCS INIT");
    videoState = "VCS0 / CHECKING OUTPUT";
    return 1;
}

int VcsSubmit(const AvcConfig *c, const AvcJob *job)
{
    if (!vcs.active || !vcs.owned)
        return 0;
    static U batch[AVC_WORDS], image[171];
    U n = AvcCommands(batch, AVC_WORDS, c, job);
    const AvcSlice *s = job->part;
    if (!n || !s->bytes || !pollReg(&ENG(0x234), 0x6001cu, 0, 150000000ULL))
        return vcsFail("CPU / VCS QUEUE");
    /* A completed ring does not by itself prove the codec wrote a frame.
     * Poison one cache line of the unreferenced target before submission. */
    Q target = vcs.picture[s->slot].pa;
    for (U i = 0; i < 16; i++)
        ((volatile U *)target)[i] = 0xa17c0035u ^ (i * 0x1020304u) ^ vcs.serial;
    cacheRange(target, 64);
    U offset = 0;
    for (U i = 0; i < job->count; i++) {
        const AvcSlice *part = job->part + i;
        memcpy((void *)(vcs.data.pa + offset), part->bytes, part->size);
        offset += part->size;
    }
    memset((void *)(vcs.data.pa + offset), 0, 128);
    cacheRange(vcs.data.pa, offset + 128);
    U seq = ++vcs.serial, ctx = ARENA + 4 * 4096 * (seq & 1);
    /* Invalidate VCS translation/bitstream caches, run the private batch,
     * then post a unique completion value after MFX writes have drained. */
    U ring[16] = {0x13044083, VCS_DONE | 4,        0, seq, 0, 0, 0x18800101, VCS_BATCH, 0, 0,
                  0x13004003, (VCS_DONE + 64) | 4, 0, seq, 0, 0};
    memset(image, 0, sizeof image);
    engineContext(image, VCS_RING, sizeof ring, VCS_BASE);
    if (!publish(cpuPtr(VCS_BATCH), batch, n) || !publish(cpuPtr(VCS_RING), ring, 16) ||
        !publish(cpuPtr(ctx) + 1024, image, 171))
        return vcsFail("CPU / VCS PUBLISH");
    _mm_mfence();
    ENG(0x230) = 0;
    ENG(0x230) = 0;
    ENG(0x230) = 4 + (seq & 1);
    ENG(0x230) = ctx | 0x11du;
    (void)ENG(0x234);
    videoJobs++;
    if (!pollReg(cpuPtr(VCS_DONE) + 16, ~0u, seq, 900000000ULL) ||
        !pollReg(&ENG(0x9c), 512, 512, 300000000ULL) || *cpuPtr(VCS_DONE) != seq)
        return vcsFail("CPU / VCS TIMEOUT");
    _mm_mfence();
    videoFences++;
    cacheRange(target, 64);
    for (U i = 0; i < 16; i++)
        if (((volatile U *)target)[i] != (0xa17c0035u ^ (i * 0x1020304u) ^ (seq - 1)))
            return 1;
    return vcsFail("CPU / NO MFX OUTPUT");
}

int VcsRead(const AvcConfig *c, U slotId, unsigned char *out)
{
    if (!vcs.active || slotId >= AVC_SLOTS || !out)
        return 0;
    VideoRegion *r = vcs.picture + slotId;
    cacheRange(r->pa, r->pages * 4096);
    AvcUnpack(c, (const unsigned char *)r->pa, out);
    return 1;
}
