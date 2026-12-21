/* MyOS 34: foreground and desktop background Intel HDA analog + HDMI stereo PCM. */
#include "sound.h"
#include "smp.h"
#include <string.h>
#ifdef MYOS_SOUND_HOST_TEST
#define SmpSubmit(x) 0u
#define SmpDone(x) 1
#define SmpCommand(x, y) 0
#define SmpCount() 1u
#define SmpNap(i) ((void)(i))
#endif
#include "pci.h"
#include "physical_memory.h"
#ifdef MYOS_SOUND_HOST_TEST
#define AllocatePageRun(n) 0ULL
#endif
#include "virtual_memory.h"
#include "fat32.h"
#include <intrin.h>
typedef unsigned char B;
typedef unsigned short W;
typedef unsigned U;
typedef unsigned long long Q;
#define BASE (VMM_BASE + 0xc0000ULL)
#define R8(x) (*(volatile B *)(BASE + (x)))
#define R16(x) (*(volatile W *)(BASE + (x)))
#define R32(x) (*(volatile U *)(BASE + (x)))
#define BLOCKS 16
#define CHUNK 4096
static PciDevice card;
static Q mem[BLOCKS + 2];
static U stream, codec, fg, wp, rp, maskC, maskR, fmt;
static volatile U volume = 20;
static int fault;

enum { OUT_AUTO, OUT_ANALOG, OUT_HDMI };

static U outMode = OUT_AUTO, selectedMode, preferred, detailed, pin, analog;
static U caps[256], seen[256], dac, audioRoute[16], pathIndex[16], pathCount;
static U codecId, hdmiSense, hdmiEld, foundAnalog, foundHdmi;
static U digi, selectedPinCaps, displayPin, gpuMapped, gpuOldAudio, gpuAudioChanged, gpuObserved;
static PciDevice gpu;
#define GPU_BASE (VMM_BASE + 0xd0000ULL)
#define GPU_CTL(i) (*(volatile U *)(GPU_BASE + 4096ULL * (i) + 0x400))
#define GPU_AUD (*(volatile U *)(GPU_BASE + 0x30c0ULL))
#define GPU_AUD_CFG(i) (*(volatile U *)(GPU_BASE + 0x3000ULL + 0x100ULL * (i)))

static SoundLog output;

static void hex(const char *label, U value)
{
    char s[64];
    int i = 0;
    while (*label && i < 53)
        s[i++] = *label++;
    for (int j = 7; j >= 0; j--)
        s[i++] = "0123456789ABCDEF"[(value >> (j * 4)) & 15];
    s[i] = 0;
    output(s);
}

static void findCard(const PciDevice *p, void *ctx)
{
    (void)ctx;
    if (p->classCode == 4 && p->subclass == 3 && p->vendor == 0x8086 &&
        (!card.vendor || p->device == 31))
        card = *p;
}

/* Only the known Gen9.5 IGD at 00:02.0; never rewrite timings/PLL/DDI mode.
 * The GOP may leave the monitor active in HDMI or DVI mode. */
static void findGpu(const PciDevice *p, void *ctx)
{
    (void)ctx;
    if (p->bus == 0 && p->device == 2 && p->function == 0 && p->vendor == 0x8086 &&
        p->classCode == 3 && ((p->id & 0xff00u) == 0x3e00u || (p->id & 0xff00u) == 0x5900u))
        gpu = *p;
}

static void delay(void)
{
    Q t = __rdtsc();
    while (__rdtsc() - t < 8000000ULL)
        _mm_pause();
}

static void closeGpu(void)
{
    if (gpuAudioChanged) {
        GPU_AUD = (GPU_AUD & ~gpuAudioChanged) | (gpuOldAudio & gpuAudioChanged);
        (void)GPU_AUD;
    }
    while (gpuMapped)
        UnmapPage(GPU_BASE + 4096ULL * (--gpuMapped));
    gpuAudioChanged = 0;
    displayPin = 0;
}

/* Match Intel's fixed KBL pin 05/06/07 to DDI B/C/D. An existing
 * HDMI transcoder is required for this optional display-side enable.
 * Leave ELD contents, pixel clock and other pipes unchanged. */
static void openGpu(int probe)
{
    Q pa;
    U saved, cmd, bar, selected = 3;
    gpu.vendor = 0;
    displayPin = 0;
    gpuMapped = 0;
    gpuAudioChanged = 0;
    gpuObserved = 0;
    PciEnumerate(findGpu, 0);
    if (!gpu.vendor) {
        output("NO SUPPORTED INTEL IGD");
        return;
    }
    hex("INTEL DISPLAY ID ", gpu.id);
    saved = __indword(0xcf8);
    __outdword(0xcf8, 0x80001004u);
    cmd = __inword(0xcfc);
    __outdword(0xcf8, saved);
    bar = gpu.bars[0];
    pa = bar & ~15u;
    if ((bar & 6) == 4)
        pa |= (Q)gpu.bars[1] << 32;
    if (!(cmd & 2) || !pa || (bar & 1) || (pa & 4095) || pa > ~0ULL - 0x66000ULL) {
        output("IGD MMIO UNAVAILABLE");
        return;
    }
    for (U i = 0; i < 4; i++) {
        Q off = i < 3 ? 0x60000ULL + 0x1000ULL * i : 0x65000ULL;
        if (!MapMmioPage(GPU_BASE + 4096ULL * i, pa + off)) {
            output("IGD MAP FAILED");
            closeGpu();
            return;
        }
        gpuMapped++;
    }
    gpuObserved = 1;
    for (U i = 0; i < 3; i++) {
        U ctl = GPU_CTL(i), port = (ctl >> 28) & 7, mode = (ctl >> 24) & 7;
        if (detailed || probe)
            hex("DISPLAY DDI CONTROL ", ctl);
        if (ctl == 0xffffffffu || !(ctl & 0x80000000u) || port < 1 || port > 3)
            continue;
        if (mode == 1) {
            output("DISPLAY IN DVI MODE - NO HDMI AUDIO");
            continue;
        }
        if (mode != 0)
            continue;
        if (preferred && preferred != port + 4)
            continue;
        if (selected == 3) {
            selected = i;
            displayPin = port + 4;
        }
    }
    if (selected == 3) {
        output("NO ACTIVE HDMI TRANSCODER");
        closeGpu();
        return;
    }
    hex("DISPLAY HDMI PIN ", displayPin);
    hex("DISPLAY TRANSCODER ", selected);
    hex("DISPLAY AUDIO CONFIG ", GPU_AUD_CFG(selected));
    gpuOldAudio = GPU_AUD;
    hex("DISPLAY AUDIO STATE ", gpuOldAudio);
    if (gpuOldAudio == 0xffffffffu) {
        output("DISPLAY AUDIO MMIO UNAVAILABLE");
        closeGpu();
        return;
    }
    if (!probe) {
        U shift = selected * 4, enable = 4u << shift, inactive = 8u << shift;
        U value = (gpuOldAudio | enable) & ~inactive;
        if (value != gpuOldAudio) {
            GPU_AUD = value;
            gpuAudioChanged = enable | inactive;
        }
        hex("DISPLAY AUDIO ENABLE ", GPU_AUD);
        /* At least ~one frame on the target Core i3; no display modeset. */
        for (int i = 0; i < 12; i++)
            delay();
    }
}

static int waitBit(U off, B bit, int on)
{
    Q t = __rdtsc();
    do {
        if (!!(R8(off) & bit) == on)
            return 1;
        _mm_pause();
    } while (__rdtsc() - t < 600000000ULL);
    return 0;
}

static U ring(U off)
{
    B cap = R8(off);
    B sel = (cap & 64) ? 2 : (cap & 32) ? 1 : 0;
    R8(off) = sel;
    return sel == 2 ? 255u : sel == 1 ? 15u : 1u;
}

static void addr(U off, Q pa)
{
    R32(off) = (U)pa;
    R32(off + 4) = (U)(pa >> 32);
}

static int rings(void)
{
    R8(0x4c) = 0;
    R8(0x5c) = 0;
    if (!waitBit(0x4c, 2, 0) || !waitBit(0x5c, 2, 0))
        return 0;
    maskC = ring(0x4e);
    maskR = ring(0x5e);
    addr(0x40, mem[0]);
    addr(0x50, mem[0] + 2048);
    R16(0x48) = 0;
    R16(0x4a) = 0x8000;
    delay();
    R16(0x4a) = 0;
    R16(0x58) = 0x8000;
    R16(0x5a) = 1;
    R8(0x5d) = 5;
    wp = rp = 0;
    R8(0x5c) = 3;
    R8(0x4c) = 2;
    return waitBit(0x4c, 2, 1) && waitBit(0x5c, 2, 1);
}
#ifdef MYOS_SOUND_HOST_TEST
extern U SoundTestVerb(U cad, U nid, U payload);

static U verb(U nid, U payload)
{
    return SoundTestVerb(codec, nid, payload);
}
#else
static U verb(U nid, U payload)
{
    if (fault)
        return 0;
    wp = (wp + 1) & maskC;
    ((volatile U *)mem[0])[wp] = (codec << 28) | (nid << 20) | payload;
    _mm_mfence();
    R16(0x48) = (W)wp;
    Q t = __rdtsc();
    do {
        if ((R16(0x58) & maskR) != rp) {
            rp = (rp + 1) & maskR;
            _mm_mfence();
            Q reply = ((volatile Q *)(mem[0] + 2048))[rp];
            R8(0x5d) = 5;
            if (((reply >> 32) & 31) == codec)
                return (U)reply;
        }
        _mm_pause();
    } while (__rdtsc() - t < 300000000ULL);
    hex("VERB TIMEOUT ", (nid << 20) | payload);
    hex("CORB RP / RIRB WP ", ((U)R16(0x4a) << 16) | R16(0x58));
    fault = 1;
    return 0;
}
#endif
static U param(U n, U id)
{
    return verb(n, 0xf0000 | id);
}

static void power(U n)
{
    verb(n, 0x70500);
    for (int i = 0; i < 10 && !fault; i++) {
        U v = verb(n, 0xf0500);
        if (detailed)
            hex("POWER STATE ", (n << 16) | (v & 65535u));
        if ((v & 0xf0u) == 0)
            return;
        delay();
    }
    if (!fault)
        hex("WARN D0 NOT CONFIRMED NODE ", n);
}

static void amp(U n, U input, U index)
{
    if (!(caps[n] & (input ? 2u : 4u)) || index > 15)
        return;
    U a = param((caps[n] & 8) ? n : fg, input ? 13 : 18);
    U gain = a & 127, steps = (a >> 8) & 127;
    if (gain > steps)
        gain = steps;
    verb(n, 0x30000 | (input ? 0x7000 : 0xb000) | (index << 8) | gain);
    if (detailed) {
        hex("AMP NODE / INDEX ", (n << 16) | (input << 8) | index);
        hex("AMP CAP ", a);
        hex("AMP LEFT ", verb(n, 0xb0000 | (input ? 0 : 0x8000) | 0x2000 | index));
        hex("AMP RIGHT ", verb(n, 0xb0000 | (input ? 0 : 0x8000) | index));
    }
}

/* First build a audioRoute without mutating connection selectors; then configure
 * only the chosen route. A branch can be revisited on a different audioRoute. */
static int route(U n, U depth)
{
    if (!n || n > 255 || seen[n] || depth >= 16 || fault)
        return 0;
    U c = caps[n], kind = (c >> 20) & 15;
    if (!c || ((c & 512) != 0) != (selectedMode == OUT_HDMI))
        return 0;
    seen[n] = 1;
    audioRoute[depth] = n;
    if (!kind) {
        U source = (c & 16) ? n : fg, pcm = param(source, 10), types = param(source, 11);
        if ((c & 1) && (pcm & 0x20000u) && (pcm & ((fmt & 0x4000) ? 32u : 64u)) && (types & 1u)) {
            dac = n;
            pathCount = depth + 1;
            seen[n] = 0;
            return 1;
        }
    } else if (kind == 2 || kind == 3 || kind == 4) {
        U list = param(n, 14), bits = (list & 128) ? 16 : 8, idx = 0, last = 0, word = 0;
        for (U j = 0; j < (list & 127) && !fault; j++) {
            if (!(j % (32 / bits)))
                word = verb(n, 0xf0200 | j);
            U flag = 1u << (bits - 1), end = word & (flag - 1),
              first = (word & flag) ? last + 1 : end;
            word >>= bits;
            last = end;
            if (end > 255 || first > end)
                continue;
            for (U child = first; child <= end && idx < 256; child++, idx++) {
                if (route(child, depth + 1)) {
                    pathIndex[depth] = idx;
                    seen[n] = 0;
                    return 1;
                }
            }
        }
    }
    seen[n] = 0;
    return 0;
}

static void configureRoute(void)
{
    for (U i = pathCount; i > 0; i--) {
        U k = i - 1, n = audioRoute[k], kind = (caps[n] >> 20) & 15;
        if (caps[n] & 1024)
            power(n);
        if (k + 1 < pathCount) {
            U len = param(n, 14) & 127;
            if (kind != 2 && (len > 1 || pathIndex[k]))
                verb(n, 0x70100 | pathIndex[k]);
            amp(n, 1, pathIndex[k]);
        }
        amp(n, 0, 0);
        if (detailed) {
            hex("ROUTE NODE ", n);
            hex("WIDGET CAPS ", caps[n]);
            if (k + 1 < pathCount)
                hex("CONNECTION INDEX ", pathIndex[k]);
        }
    }
}

/* Return 1 if ELD advertises the requested 2ch PCM16 mode; 0 if ELD
 * is absent/unreadable; -1 if valid ELD explicitly lacks this format. */
static int eldCheck(U n, U sense)
{
    B eld[128];
    U count, size;
    if (!(sense & 0x40000000u))
        return 0;
    size = verb(n, 0xf2e08) & 255u;
    if (size < 20)
        return 0;
    if (size > sizeof(eld))
        size = (U)sizeof(eld);
    for (U i = 0; i < size && !fault; i++) {
        U r = verb(n, 0xf2f00 | i);
        if (!(r & 0x80000000u))
            return 0;
        eld[i] = (B)r;
    }
    if (fault)
        return 0;
    if ((eld[0] >> 3) != 2)
        return 0;
    count = (eld[5] >> 4) & 15;
    U start = 20u + (eld[4] & 31u), rate = (fmt & 0x4000) ? 2u : 4u;
    if (start + 3u * count > size)
        return 0;
    if (detailed) {
        hex("ELD SIZE ", size);
        hex("ELD SAD COUNT ", count);
        hex("ELD CONNECT TYPE ", (eld[5] >> 2) & 3u);
    }
    /* DP is not HDMI; this version implements HDMI only. */
    if (((eld[5] >> 2) & 3u) != 0)
        return -1;
    for (U i = 0; i < count; i++) {
        B *a = eld + start + 3 * i;
        if (((a[0] >> 3) & 15u) == 1 && (a[0] & 7) >= 1 && (a[1] & rate) && (a[2] & 1))
            return 1;
    }
    return -1;
}

static void intelPins(U id)
{
    if (id == 0x8086280bu || id == 0x80862809u) {
        U v = verb(8, 0xf8100);
        if (v != 0xffffffffu && !fault && !(v & 1))
            verb(8, 0x78100 | (v & 255u) | 1u);
    }
}

static int discover(U present, int probe, U want)
{
    int found = 0;
    for (codec = 0; codec < 15 && !fault; codec++) {
        if (!(present & (1u << codec)))
            continue;
        U id = param(0, 0);
        if (!id || id == 0xffffffffu)
            continue;
        hex("CODEC ID ", id);
        hex("CODEC ADDRESS ", codec);
        intelPins(id);
        U groups = param(0, 4), g = (groups >> 16) & 255;
        for (U k = 0; k < (groups & 255) && g + k < 256 && !fault; k++) {
            fg = g + k;
            if ((param(fg, 5) & 255) != 1)
                continue;
            power(fg);
            if (detailed && want != OUT_HDMI && (id >> 16) == 0x10ecu) {
                hex("GPIO CAP ", param(fg, 17));
                hex("GPIO DATA ", verb(fg, 0xf1500));
                hex("GPIO ENABLE ", verb(fg, 0xf1600));
                hex("GPIO DIRECTION ", verb(fg, 0xf1700));
            }
            U nodes = param(fg, 4), start = (nodes >> 16) & 255, end = start + (nodes & 255);
            if (end > 256)
                continue;
            for (U i = 0; i < 256; i++)
                caps[i] = 0;
            for (U i = start; i < end; i++)
                caps[i] = param(i, 9);
            /* Connected HDMI before analog; analog order line/speaker/headphone. */
            for (U pass = 0; pass < 4; pass++)
                for (U i = start; i < end && !fault; i++) {
                    if (((caps[i] >> 20) & 15) != 4)
                        continue;
                    U pc = param(i, 12), cfg = verb(i, 0xf1c00), type = (cfg >> 20) & 15;
                    int digital = !!(caps[i] & 512), hdmi = digital && !!(pc & 128);
                    if (!(pc & 16))
                        continue;
                    if (hdmi) {
                        if (pass != 0)
                            continue;
                    } else if (digital || pass == 0 || type != pass - 1 || (cfg >> 30) == 1)
                        continue;
                    U sense = verb(i, 0xf0900);
                    if (probe) {
                        hex(hdmi ? "HDMI OUTPUT PIN " : "ANALOG OUTPUT PIN ", i);
                        hex("PIN CONFIG ", cfg);
                        hex("PIN SENSE ", sense);
                        hex("PIN CAPS ", pc);
                        if (hdmi) {
                            foundHdmi++;
                            if (sense & 0x80000000u)
                                output("HDMI PRESENT");
                            if (sense & 0x40000000u)
                                output("HDMI ELD VALID");
                            else
                                output("HDMI ELD NOT VALID");
                            if (detailed)
                                (void)eldCheck(i, sense);
                        } else
                            foundAnalog++;
                        if (detailed) {
                            hex("PIN CONTROL ", verb(i, 0xf0700));
                            hex("PIN CONNECTION ", verb(i, 0xf0100));
                            if (pc & 0x10000u)
                                hex("EAPD STATE ", verb(i, 0xf0c00));
                        }
                        found = 1;
                        continue;
                    }
                    if ((U)(hdmi ? OUT_HDMI : OUT_ANALOG) != want || (preferred && i != preferred))
                        continue;
                    if (hdmi) {
                        if (id == 0x8086280bu && gpuObserved && !displayPin)
                            continue;
                        if (displayPin && i != displayPin)
                            continue;
                        /* No random disconnected output: require presence or an
                     * active mapped Intel HDMI port. */
                        if (!(sense & 0x80000000u) && !(id == 0x8086280bu && displayPin == i))
                            continue;
                        int check = eldCheck(i, sense);
                        if (check < 0) {
                            output("HDMI ELD REJECTS PCM16 STEREO");
                            continue;
                        }
                        hdmiSense = sense;
                        hdmiEld = check > 0 ? 1u : 0u;
                    }
                    selectedMode = want;
                    for (U j = 0; j < 256; j++)
                        seen[j] = 0;
                    if (!route(i, 0))
                        continue;
                    pin = i;
                    analog = type;
                    selectedPinCaps = pc;
                    codecId = id;
                    output(hdmi ? "OUTPUT HDMI" : "OUTPUT ANALOG");
                    hex("PIN / DAC ", (pin << 16) | dac);
                    configureRoute();
                    return !fault;
                }
        }
    }
    return found;
}

/* CEA stereo Audio InfoFrame: speaker allocation 0, 2 channels;
 * coding type/rate/sample size are taken from the PCM stream. */
static int setupHdmi(void)
{
    U cap = verb(pin, 0xf2e00) & 255u;
    B frame[14] = {0x84, 1, 10, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    U sum = 0;
    for (U i = 0; i < sizeof(frame); i++)
        sum += frame[i];
    frame[3] = (B)(0u - sum);
    hex("HDMI PIN SENSE ", hdmiSense);
    if (!hdmiEld)
        output("HDMI ELD MISSING - TRY STEREO");
    hex("HDMI DIP SIZE ", cap);
    if (cap < sizeof(frame)) {
        output("HDMI INFOFRAME BUFFER UNAVAILABLE");
        return 0;
    }
    verb(dac, 0x72d01); /* two active channels */
    digi = verb(dac, 0xf0d00);
    verb(dac, 0x70d00 | ((digi & 255u) & ~0x22u) | 1u); /* DIGEN, PCM, no validity override */
    for (U i = 0; i < 8; i++)
        verb(pin, 0x73400 | ((i < 2 ? i : 15u) << 4) | i);
    verb(pin, 0x73000);
    verb(pin, 0x73200);
    verb(pin, 0x73000);
    for (U i = 0; i < sizeof(frame); i++)
        verb(pin, 0x73100 | frame[i]);
    verb(pin, 0x73000);
    verb(pin, 0x732c0);
    U digital = verb(dac, 0xf0d00), count = verb(dac, 0xf2d00), txMode = verb(pin, 0xf3200);
    if (fault)
        return 0;
    if (detailed) {
        hex("HDMI DIGITAL CONTROL ", digital);
        hex("HDMI CONVERTER CHANNELS ", count);
        hex("HDMI INFOFRAME TX ", txMode);
    }
    if ((digital & 0x23) != 1) {
        output("HDMI PCM ENABLE FAILED");
        return 0;
    }
    if ((count & 15) != 1) {
        output("HDMI STEREO SETUP FAILED");
        return 0;
    }
    if ((txMode & 0xc0) != 0xc0) {
        output("HDMI INFOFRAME TX FAILED");
        return 0;
    }
    return !fault;
}

static U frames, channels, tone;
static B raw[CHUNK];

static U le(const B *p)
{
    return (U)p[0] | ((U)p[1] << 8) | ((U)p[2] << 16) | ((U)p[3] << 24);
}

static int readN(U n)
{
    return n <= CHUNK && FatUploadRead(raw, n) == (int)n;
}

static int wave(U size)
{
    if (size < 44 || !readN(12) || le(raw) != 0x46464952 || le(raw + 8) != 0x45564157)
        return 0;
    U left = le(raw + 4);
    if (left < 4 || left > size - 8)
        return 0;
    left -= 4;
    channels = 0;
    while (left >= 8) {
        if (!readN(8))
            return 0;
        U tag = le(raw), n = le(raw + 4);
        left -= 8;
        if (n > left)
            return 0;
        if (tag == 0x61746164) {
            if (!channels || !n || n % (2 * channels))
                return 0;
            frames = n / (2 * channels);
            return 1;
        }
        if (tag == 0x20746d66 && n < 16)
            return 0;
        n += (n & 1);
        if (n > left)
            return 0;
        left -= n;
        if (tag == 0x20746d66) {
            if (n < 16 || !readN(16))
                return 0;
            U rate = le(raw + 4);
            channels = le(raw) >> 16;
            if ((le(raw) & 65535) != 1 || (channels != 1 && channels != 2) ||
                le(raw + 12) != 0x100000 + 2 * channels || (rate != 48000 && rate != 44100) ||
                le(raw + 8) != rate * channels * 2)
                return 0;
            fmt = rate == 48000 ? 17 : 0x4011;
            n -= 16;
        }
        while (n) {
            U step = n > CHUNK ? CHUNK : n;
            if (!readN(step))
                return 0;
            n -= step;
        }
    }
    return 0;
}

static U desktop, worker, cachePages, cacheOffset;
static B *cache;
static volatile long stopAudio, pausedAudio;
static int movieOwner, heldAudio;
static const char *statusAudio = "IDLE";

static int mpRead(B *dst, U n)
{
    if (!cache)
        return FatUploadRead(dst, n);
    if (cacheOffset > cachePages * 4096 || n > cachePages * 4096 - cacheOffset)
        return -1;
    memcpy(dst, cache + cacheOffset, n);
    cacheOffset += n;
    return (int)n;
}

#include "mp3.inc"

static int fillBlock(U slot)
{
    short *dst = (short *)mem[slot + 2];
    if (isMp) {
        int ok = mpBlock(dst);
        _mm_mfence();
        return ok;
    }
    U n = frames > 1024 ? 1024 : frames;
    if (!tone && n && !readN(n * channels * 2))
        return 0;
    for (U i = 0; i < 1024; i++) {
        int left = 0, right = 0;
        if (i < n) {
            if (tone) {
                U pos = 48000 - frames + i, part = pos % 16000;
                U period = pos < 16000 ? 100 : pos < 32000 ? 80 : 60;
                int t = (int)((part % period) * 4 * 12000 / period);
                int env = part < 480      ? (int)part
                          : part >= 14400 ? 0
                          : part > 13920  ? 14400 - (int)part
                                          : 480;
                left = right = ((t < 24000 ? t : 48000 - t) - 12000) * env / 480;
            } else {
                left = ((short *)raw)[i * channels];
                right = channels == 1 ? left : ((short *)raw)[i * channels + 1];
            }
        }
        dst[i * 2] = (short)(left * (int)volume / 100);
        dst[i * 2 + 1] = (short)(right * (int)volume / 100);
    }
    frames -= n;
    _mm_mfence();
    return 1;
}

static const char *play(void)
{
    U sd = stream;
    if (!sd)
        return "NO OUTPUT STREAM";
    R8(sd) = 0;
    if (!waitBit(sd, 2, 0))
        return "STOP TIMEOUT";
    R8(sd) = 1;
    if (!waitBit(sd, 1, 1))
        return "STREAM RESET TIMEOUT";
    R8(sd) = 0;
    if (!waitBit(sd, 1, 0))
        return "STREAM READY TIMEOUT";
    U *bdl = (U *)mem[1];
    for (U i = 0; i < BLOCKS; i++) {
        bdl[i * 4] = (U)mem[i + 2];
        bdl[i * 4 + 1] = (U)(mem[i + 2] >> 32);
        bdl[i * 4 + 2] = CHUNK;
        bdl[i * 4 + 3] = 0;
        if (!fillBlock(i))
            return isMp ? mpError : "WAV READ ERROR";
    }
    R8(sd + 3) = 0x1c;
    R8(sd + 2) = 0x10;
    R32(sd + 8) = BLOCKS * CHUNK;
    R16(sd + 12) = BLOCKS - 1;
    R16(sd + 18) = (W)fmt;
    addr(sd + 24, mem[1]);
    verb(dac, 0x20000 | fmt);
    verb(dac, 0x70610);
    U pc = selectedPinCaps;
    verb(pin, 0x70740 | ((selectedMode == OUT_ANALOG && analog == 2 && (pc & 8)) ? 128 : 0));
    if (selectedMode == OUT_ANALOG && (pc & 0x10000u)) {
        U eapd = verb(pin, 0xf0c00);
        verb(pin, 0x70c00 | (eapd & 255u) | 2u);
    }
    if (selectedMode == OUT_HDMI && !setupHdmi())
        return "HDMI SETUP FAILED";
    hex("CODEC ", codecId);
    hex("STREAM FORMAT ", fmt);
    hex("STREAM TAG ", verb(dac, 0xf0600));
    if (detailed)
        hex("CONVERTER FORMAT ", verb(dac, 0xa0000));
    hex("PIN CONTROL ", verb(pin, 0xf0700));
    if (detailed)
        hex("PIN SENSE ", verb(pin, 0xf0900));
    if (selectedMode == OUT_ANALOG && (pc & 0x10000u))
        hex("EAPD STATE ", verb(pin, 0xf0c00));
    if (fault)
        return "CODEC SETUP TIMEOUT";
    return 0;
}

#define COOPERATIVE 0xffffffffu
static U previousPos;
static volatile long audioMs;
static Q bytesDone, lastMove;

static void startDma(void)
{
    previousPos = 0;
    bytesDone = 0;
    audioMs = 0;
    delay();
    _mm_mfence();
    R8(stream) = 2;
    lastMove = __rdtsc();
}

static const char *pump(U core)
{
    U sd = stream, total = frames;
    if (core != COOPERATIVE)
        startDma();
    U prev = previousPos;
    Q done = bytesDone, t = lastMove;
    while (isMp ? (!endMp || done < sentMp * 4 + 19200) : done < (Q)total * 4 + 19200) {
        /* Drain PS/2 movement during foreground playback so Esc is reachable. */
        if (stopAudio)
            return "PLAYBACK STOPPED";
        if (pausedAudio) {
            if (!heldAudio) {
                R8(sd) = 0;
                waitBit(sd, 2, 0);
                heldAudio = 1;
            }
            if (core == COOPERATIVE)
                return 0;
            if (core)
                SmpNap(core);
            continue;
        }
        if (heldAudio) {
            R8(sd) = 2;
            heldAudio = 0;
            t = lastMove = __rdtsc();
        }
        B st = cache ? 0 : __inbyte(0x64);
        if (st & 1) {
            B key = __inbyte(0x60);
            if (!(st & 0xe0) && key == 1)
                return "PLAYBACK STOPPED";
        }
        if (R8(sd + 3) & 24)
            return "HDA DMA ERROR";
        U pos = R32(sd + 4) % (BLOCKS * CHUNK);
        if (pos != prev) {
            U delta = (pos + BLOCKS * CHUNK - prev) % (BLOCKS * CHUNK);
            if (delta >= (BLOCKS - 1) * CHUNK)
                return "HDA BUFFER UNDERRUN";
            done += delta;
            t = __rdtsc();
            if (isMp && rateMp)
                audioMs = (long)(done * 250 / rateMp);
            for (U b = prev / CHUNK; b != pos / CHUNK; b = (b + 1) % BLOCKS)
                if (!fillBlock(b))
                    return isMp ? mpError : "WAV READ ERROR";
            prev = pos;
        } else if (__rdtsc() - t > 4000000000ULL)
            return "HDA DMA STALLED";
        if (core == COOPERATIVE) {
            previousPos = prev;
            bytesDone = done;
            lastMove = t;
            return 0;
        }
        if (core)
            SmpNap(core);
        else
            _mm_pause();
    }
    if (cache)
        return "PLAYBACK COMPLETE";
    hex("DMA BYTES ", (U)done);
    output("DMA COMPLETE - CHECK AUDIBLE SOUND");
    return "PLAYBACK COMPLETE";
}

static struct {
    U cfg, allocated;
    W cmd;
} pending;

static void audioJob(U core)
{
    statusAudio = pump(core);
    R8(stream) = 0;
    waitBit(stream, 2, 0);
}

static const char *releaseAudio(U cfg, U saved, W cmd, U mapped, U allocated, int active, int probe,
                                const char *result);

static const char *run(int probe)
{
    card.vendor = 0;
    PciEnumerate(findCard, 0);
    if (!card.vendor)
        return "NO INTEL HDA PCI DEVICE";
    hex("INTEL HDA ", (card.vendor << 16) | card.id);
    U bar = card.bars[0], mapped = 0, allocated = 0;
    Q pa = bar & ~15u;
    if ((bar & 6) == 4)
        pa |= (Q)card.bars[1] << 32;
    if (!pa || (bar & 1) || (pa & 4095))
        return "INVALID HDA BAR";
    U saved = __indword(0xcf8),
      cfg = 0x80000004u | (card.bus << 16) | (card.device << 11) | (card.function << 8);
    __outdword(0xcf8, cfg);
    W cmd = __inword(0xcfc);
    const char *result = "HDA MAP FAILED";
    int active = 0;
    stream = 0;
    fault = 0;
    pin = 0;
    dac = 0;
    digi = 0;
    selectedMode = 0;
    gpuObserved = 0;
    foundAnalog = foundHdmi = 0;
    if (probe)
        fmt = 17;
    if (outMode != OUT_ANALOG || probe)
        openGpu(probe);
    __outdword(0xcf8, cfg);
    for (; mapped < 4; mapped++)
        if (!MapMmioPage(BASE + 4096ULL * mapped, pa + 4096ULL * mapped))
            goto end;
    __outword(0xcfc, (W)((cmd | 0x402) & ~4u));
    U cap = R16(0);
    if (!cap || cap == 65535) {
        result = "HDA REGISTERS UNAVAILABLE";
        goto end;
    }
    hex("GCAP ", cap);
    R32(0x20) = 0;
    R32(8) = 0;
    delay();
    if (!waitBit(8, 1, 0)) {
        result = "HDA RESET FAILED";
        goto end;
    }
    R32(8) = 1;
    if (!waitBit(8, 1, 1)) {
        result = "HDA START FAILED";
        goto end;
    }
    for (int j = 0; j < 6; j++)
        delay();
    U present = R16(14) & 0x7fff;
    hex("CODEC MASK ", present);
    if (!present) {
        result = "NO CODEC RESPONSE";
        goto end;
    }
    for (U i = 0; i < (probe ? 1u : BLOCKS + 2u); i++) {
        Q p = AllocatePhysicalPage();
        if (!p) {
            result = "NO AUDIO MEMORY";
            goto end;
        }
        mem[allocated++] = p;
        if (!(cap & 1) && p >> 32) {
            result = "AUDIO NEEDS LOW MEMORY";
            goto end;
        }
        for (U j = 0; j < 512; j++)
            ((Q *)p)[j] = 0;
    }
    R32(0x70) = 0;
    R32(0x74) = 0;
    __outword(0xcfc, (W)(cmd | 0x406));
    active = 1;
    if (!rings()) {
        result = "HDA RING START FAILED";
        goto end;
    }
    if (probe) {
        if (!discover(present, 1, OUT_AUTO) || fault)
            result = fault ? "CODEC VERB TIMEOUT" : "NO AUDIO OUTPUT";
        else {
            hex("ANALOG PINS ", foundAnalog);
            hex("HDMI PINS ", foundHdmi);
            result = foundHdmi ? "DISPLAY AUDIO FOUND" : "ANALOG OUTPUT FOUND";
        }
        goto end;
    }
    int found = 0;
    if (outMode != OUT_ANALOG)
        found = discover(present, 0, OUT_HDMI);
    if (!found && !fault && outMode != OUT_HDMI)
        found = discover(present, 0, OUT_ANALOG);
    if (!found) {
        result = fault                 ? "CODEC VERB TIMEOUT"
                 : outMode == OUT_HDMI ? "NO ACTIVE HDMI AUDIO PIN"
                                       : "NO COMPATIBLE AUDIO OUTPUT";
        goto end;
    }
    if (cap & 0xf000)
        stream = 128 + 32 * ((cap >> 8) & 15);
    result = play();
    if (!result) {
        stopAudio = pausedAudio = 0;
        heldAudio = 0;
        if (cache) {
            pending.cfg = cfg;
            pending.cmd = cmd;
            pending.allocated = allocated;
            __outdword(0xcf8, saved);
            worker = SmpSubmit(audioJob);
            if (worker)
                return "MP3 BACKGROUND - STOP / NOWPLAYING";
            worker = COOPERATIVE;
            startDma();
            return "MP3 BACKGROUND - SHARED CPU";
        } else
            result = pump(0);
    }
end:
    return releaseAudio(cfg, saved, cmd, mapped, allocated, active, probe, result);
}

static const char *releaseAudio(U cfg, U saved, W cmd, U mapped, U allocated, int active, int probe,
                                const char *result)
{
    int safe = 1;
    __outdword(0xcf8, cfg);
    if (active) {
        if (stream && !probe) {
            R8(stream) = 0;
            waitBit(stream, 2, 0);
            if (!fault && dac)
                verb(dac, 0x70600);
            if (!fault && selectedMode == OUT_HDMI && pin) {
                verb(pin, 0x73000);
                verb(pin, 0x73200);
                verb(dac, 0x70d00 | (digi & 254u));
            }
        }
        R8(0x4c) = 0;
        R8(0x5c) = 0;
        R32(8) = 0;
        delay();
        safe = waitBit(8, 1, 0);
        __outword(0xcfc, (W)((cmd | 2) & ~4u));
        safe = safe && !(__inword(0xcfc) & 4);
        if (!safe)
            result = "DMA STOP FAILED / PAGES RESERVED";
    }
    if (mapped == 4)
        __outword(0xcfc, (W)(cmd & ~4u));
    __outdword(0xcf8, saved);
    if (safe)
        while (allocated)
            FreePhysicalPage(mem[--allocated]);
    while (mapped)
        UnmapPage(BASE + 4096ULL * (--mapped));
    closeGpu();
    return result;
}

static void quiet(const char *s)
{
    (void)s;
}

static void clearCache(void)
{
    while (cachePages)
        FreePhysicalPage((Q)cache + 4096ULL * (--cachePages));
    cache = 0;
    cacheOffset = 0;
    isMp = 0;
}

void SoundPoll(void)
{
    if (worker == COOPERATIVE) {
        const char *s = pump(COOPERATIVE);
        if (!s)
            return;
        statusAudio = s;
    }
    if (worker && (worker == COOPERATIVE || SmpDone(worker))) {
        statusAudio = releaseAudio(pending.cfg, __indword(0xcf8), pending.cmd, 4, pending.allocated,
                                   1, 0, statusAudio);
        clearCache();
        worker = 0;
        movieOwner = 0;
    }
}

int SoundBusy(void)
{
    SoundPoll();
    return worker != 0;
}

static void stopPlayer(void)
{
    if (!worker)
        return;
    _InterlockedExchange(&stopAudio, 1);
    while (worker != COOPERATIVE && !SmpDone(worker))
        _mm_pause();
    SoundPoll();
}
#ifdef MYOS_SMP
#include "player.h"
#include "gpu.h"

void MoviePauseAudio(int pause)
{
    if (movieOwner)
        _InterlockedExchange(&pausedAudio, pause);
}

void MovieStopAudio(void)
{
    if (movieOwner)
        stopPlayer();
}

int MovieElapsed(void)
{
    return movieOwner && worker ? (int)audioMs : -1;
}

int MovieSoundActive(void)
{
    return movieOwner && SoundBusy();
}

int MovieAudio(const B *p, U n)
{
    stopPlayer();
    audioMs = 0;
    if (!n || n > 128 * 1024 * 1024)
        return 0;
    cache = (B *)AllocatePageRun((n + 4095) / 4096);
    if (!cache)
        return 0;
    cachePages = (n + 4095) / 4096;
    memcpy(cache, p, n);
    output = quiet;
    tone = frames = detailed = 0;
    isMp = 1;
    if (n > 4 && p[0] == 'A' && p[1] == 'C' && (p[2] == 3 || p[2] == 4) &&
        (p[3] == 1 || p[3] == 2)) {
        aacMode = 1;
        cacheOffset = 4;
        leftMp = n - 4;
        rateMp = p[2] == 3 ? 48000 : 44100;
        fmt = rateMp == 48000 ? 17 : 0x4011;
        channels = p[3];
        sentMp = 0;
        endMp = 0;
        mpError = 0;
        availMp = offsetMp = countMp = usedMp = 0;
        if (AacBegin((int)rateMp, (int)channels) && mpNext())
            run(0);
    } else if (mpStart(n))
        run(0);
    if (!worker) {
        clearCache();
        return 0;
    }
    movieOwner = 1;
    return 1;
}
#endif
void SoundDesktop(int active)
{
    if (!active)
        stopPlayer();
    desktop = (U)active;
}

static const char *background(U size)
{
    const char *reason = "MP3 NEEDS FREE RAM";
    if (!size || size > 128u * 1024 * 1024) {
        FatUploadClose();
        return "X MP3 LIMIT 128 MIB";
    }
    U pages = (size + 4095) / 4096;
    cache = (B *)AllocatePageRun(pages);
    if (cache) {
        cachePages = pages;
        if (FatUploadRead(cache, size) != (int)size)
            reason = "MP3 READ ERROR";
        else
            reason = 0;
    }
    FatUploadClose();
    if (!reason) {
        isMp = 1;
        frames = 0;
        reason = mpStart(size) ? run(0) : (mpError ? mpError : "NO MP3 AUDIO");
    }
    if (!worker) {
        clearCache();
        statusAudio = reason;
    }
    return reason;
}

static const char *filePlay(const char *path)
{
    U size;
    if (SoundBusy())
        stopPlayer();
    if (!FatUploadBegin(path, &size))
        return "CANNOT OPEN AUDIO";
    tone = 0;
    if (desktop && mpExtension(path))
        return background(size);
    if (mpExtension(path)) {
        isMp = 1;
        frames = 0;
        const char *status = mpStart(size) ? run(0) : (mpError ? mpError : "NO MP3 AUDIO");
        isMp = 0;
        FatUploadClose();
        return status;
    }
    const char *s = wave(size) ? run(0) : "USE PCM16 WAV 44100/48000 MONO OR STEREO";
    FatUploadClose();
    return s;
}

const char *SoundPlay(const char *path)
{
    output = quiet;
    detailed = 0;
    return filePlay(path);
}

static int match(const char **line, const char *word)
{
    const char *p = *line;
    while (*word) {
        char c = *p++;
        if (c >= 'a' && c <= 'z')
            c -= 32;
        if (c != *word++)
            return 0;
    }
    if (*p && *p != ' ')
        return 0;
    while (*p == ' ')
        p++;
    *line = p;
    return 1;
}

int SoundCommand(const char *line, SoundLog log)
{
    SoundPoll();
    if (SmpCommand(line, log))
        return 1;
#ifdef MYOS_SMP
    if (GpuCommand(line, log)) {
        const char *arg = line;
        if (match(&arg, "VDECSTAT"))
            VideoStats(log);
        return 1;
    }
    const char *path = line;
    if (match(&path, "MP4") || (match(&path, "PLAY") && VideoPath(path))) {
        if (!VideoQueue(path))
            log("MP4 /TEST35.MP4");
        else if (!desktop && !VideoDesktop())
            log("CANNOT OPEN PLAYER");
        return 1;
    }
#endif
    const char *check = line;
    if (match(&check, "STOP") && !*check) {
        stopPlayer();
        log(statusAudio);
        return 1;
    }
    check = line;
    if (match(&check, "NOWPLAYING") && !*check) {
        log(worker ? "MP3 PLAYING" : statusAudio);
        return 1;
    }
    if (worker) {
        check = line;
        if (match(&check, "PLAY") && *check)
            stopPlayer();
        else if (!match(&check, "VOLUME")) {
            if ((line[0] == 'S' || line[0] == 's') && (line[1] == 'O' || line[1] == 'o') &&
                (line[2] == 'U' || line[2] == 'u')) {
                log("STOP MP3 FIRST");
                return 1;
            }
            return 0;
        }
    }
    output = log;
    detailed = 0;
    if (match(&line, "SOUNDOUT")) {
        if (*line) {
            if (match(&line, "HDMI") && !*line)
                outMode = OUT_HDMI;
            else if (match(&line, "ANALOG") && !*line)
                outMode = OUT_ANALOG;
            else if (match(&line, "AUTO") && !*line)
                outMode = OUT_AUTO;
            else {
                log("SOUNDOUT AUTO | HDMI | ANALOG");
                return 1;
            }
            preferred = 0;
        }
        log(outMode == OUT_HDMI     ? "SOUNDOUT HDMI"
            : outMode == OUT_ANALOG ? "SOUNDOUT ANALOG"
                                    : "SOUNDOUT AUTO");
        return 1;
    }
    if (match(&line, "SOUNDDIAG")) {
        detailed = 1;
        log(run(1));
        return 1;
    }
    if (match(&line, "SOUNDTRACE")) {
        detailed = 1;
        tone = 1;
        fmt = 17;
        frames = 48000;
        log(run(0));
        return 1;
    }
    if (match(&line, "SOUNDPIN")) {
        U n = 0;
        if (!*line) {
            hex("OUTPUT PIN (00=AUTO) ", preferred);
            return 1;
        }
        while (*line) {
            U c = (B)*line++;
            if (c >= 'a' && c <= 'f')
                c -= 32;
            if (c >= '0' && c <= '9')
                c -= '0';
            else if (c >= 'A' && c <= 'F')
                c = c - 'A' + 10;
            else {
                log("SOUNDPIN 00-FF (HEX)");
                return 1;
            }
            n = n * 16 + c;
            if (n > 255) {
                log("PIN OUT OF RANGE");
                return 1;
            }
        }
        preferred = n;
        hex("OUTPUT PIN (00=AUTO) ", n);
    } else if (match(&line, "SOUNDINFO")) {
        log(run(1));
        log("Helix DNA Client technology included. Copyright (c) RealNetworks, Inc., 1995-2002. All rights reserved.");
    } else if (match(&line, "SOUNDTEST")) {
        tone = 1;
        fmt = 17;
        frames = 48000;
        log(run(0));
    } else if (match(&line, "PLAY"))
        log(*line ? filePlay(line) : "PLAY /SONG.MP3 OR /SONG.WAV");
    else if (match(&line, "VOLUME")) {
        if (*line) {
            U v = 0;
            while (*line >= '0' && *line <= '9' && v <= 100)
                v = v * 10 + (U)(*line++ - '0');
            if (*line || v > 100) {
                log("VOLUME 0-100");
                return 1;
            }
            volume = v;
        }
        char s[] = "VOLUME 000%";
        s[7] = (char)('0' + volume / 100);
        s[8] = (char)('0' + volume / 10 % 10);
        s[9] = (char)('0' + volume % 10);
        log(s);
    } else
        return 0;
    return 1;
}
