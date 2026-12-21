#pragma once

/* Progressive AVC, bounded full-picture submissions. No pointers from the
 * file are ever used as engine addresses. Each slot owns NV12 and DMV pages. */
enum {
    AVC_REFS = 4,
    AVC_SLOTS = AVC_REFS + 2,
    AVC_SLICES = 6,
    AVC_WORDS = 1024,
    AVC_MAX_NAL = 4 * 1024 * 1024
};

typedef struct {
    unsigned mbw, mbh, width, height, frameBits, pocBits, maxRefs, direct8;
    unsigned sps, pps, cabac, transform, constrained, deblock, defaultL0, defaultL1;
    int initialQp, cb, cr;
    unsigned fullRange, matrix;
} AvcConfig;

typedef struct {
    unsigned slot, poc;
} AvcRef;

typedef struct {
    AvcRef ref[AVC_REFS]; /* newest short-term reference first */
    unsigned count, number, previousPoc, pocBase;
} AvcDpb;

typedef struct {
    const unsigned char *bytes;
    unsigned firstMb, idrId, size, headerBits, kind, idr, reference, spatial, cabacInit;
    unsigned qp, filter, l0, l1, frame, poc, slot, refCount;
    int alpha, beta;
    AvcRef ref[AVC_REFS];
} AvcSlice;

typedef struct {
    unsigned count;
    AvcSlice part[AVC_SLICES];
} AvcJob;

int AvcParameters(AvcConfig *, const unsigned char *, unsigned, const unsigned char *, unsigned);
int AvcPicture(const AvcConfig *, AvcDpb *, AvcJob *, const unsigned char *, unsigned, unsigned,
               unsigned);
unsigned AvcCommands(unsigned *, unsigned, const AvcConfig *, const AvcJob *);
void AvcUnpack(const AvcConfig *, const unsigned char *, unsigned char *);
unsigned AvcStride(const AvcConfig *);
unsigned AvcRows(const AvcConfig *);

/* Private PPGTT layout, with gaps between surfaces. */
enum {
    AVC_DATA = 0x02000000,
    AVC_ROWS = 0x02500000,
    AVC_OUTPUT = 0x03000000,
    AVC_MOTION = 0x05000000,
    AVC_TILE_BYTES = 0x400000,
    AVC_DMV_BYTES = 0x100000
};

int VcsRequested(void);
int VcsStart(const AvcConfig *);
int VcsSubmit(const AvcConfig *, const AvcJob *);
int VcsRead(const AvcConfig *, unsigned, unsigned char *);
void VcsStop(void);
void VcsResult(const char *, unsigned);
