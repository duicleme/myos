/* Gen9 MFX AVC long format. All addresses are fixed PPGTT offsets, never
 * bitstream values. The CPU submits only a complete, bounded command list. */
#include "avc_vld.h"
#include <string.h>
#include <emmintrin.h>
typedef unsigned U;
typedef unsigned char B;

U AvcStride(const AvcConfig *c)
{
    return (c->mbw * 16 + 127) & ~127u;
}

U AvcRows(const AvcConfig *c)
{
    return (c->mbh * 16 + 31) & ~31u;
}

static U surface(U i)
{
    return AVC_OUTPUT + i * AVC_TILE_BYTES;
}

static U motion(U i)
{
    return AVC_MOTION + i * AVC_DMV_BYTES;
}

static U *emit(U **end, U opcode, U words)
{
    U *p = *end;
    *end += words;
    p[0] = opcode | (words - 2);
    return p;
}

/* The largest picture header is 207 dwords. Each slice takes at most
 * 108 more, including direct-mode state and both reference lists. */
typedef char AvcBatchFitsPage[(208 + AVC_SLICES * 108 <= AVC_WORDS) ? 1 : -1];

U AvcCommands(U *out, U capacity, const AvcConfig *c, const AvcJob *job)
{
    if (!out || capacity < AVC_WORDS || !c || !c->mbw || c->mbw > 120 || !c->mbh || c->mbh > 68 ||
        !job || !job->count || job->count > AVC_SLICES)
        return 0;
    U total = 0;
    for (U k = 0; k < job->count; k++) {
        const AvcSlice *a = &job->part[k];
        if (!a->bytes || !a->size || a->size > AVC_MAX_NAL - total ||
            a->headerBits >= a->size * 8 || a->slot >= AVC_SLOTS || a->slot != job->part[0].slot ||
            a->refCount > AVC_REFS || a->l0 > a->refCount || a->l1 > a->refCount || a->kind > 2 ||
            (a->kind == 1 && a->refCount < 2) || a->firstMb >= c->mbw * c->mbh ||
            (k ? a->firstMb <= job->part[k - 1].firstMb : a->firstMb != 0))
            return 0;
        for (U i = 0; i < a->refCount; i++)
            if (a->ref[i].slot >= AVC_SLOTS || a->ref[i].slot == a->slot)
                return 0;
        total += a->size;
    }
    const AvcSlice *s = job->part;
    memset(out, 0, AVC_WORDS * sizeof(U));
    U *end = out;
    int post = s->filter != 1;
    U *p = emit(&end, 0x70000000, 5); /* PIPE_MODE_SELECT */
    p[1] = (1u << 17) | (post ? 512u : 256u) | 2;
    p = emit(&end, 0x70010000, 6); /* NV12, Y major tiles */
    p[2] = ((c->mbh * 16 - 1) << 18) | ((c->mbw * 16 - 1) << 4);
    p[3] = 0x48000003 | ((AvcStride(c) - 1) << 3);
    p[4] = AvcRows(c);
    p = emit(&end, 0x70020000, 61); /* PIPE_BUF_ADDR */
    p[post ? 4 : 1] = surface(s->slot);
    p[13] = AVC_ROWS;
    p[16] = AVC_ROWS + 0x10000;
    for (U i = 0; i < s->refCount; i++)
        p[19 + 2 * i] = surface(s->ref[i].slot);
    p = emit(&end, 0x70040000, 10); /* BSP row stores */
    p[1] = AVC_ROWS + 0x20000;
    p[4] = AVC_ROWS + 0x30000;
    for (U q = 0; q < (c->transform ? 4u : 2u); q++) {
        p = emit(&end, 0x70070000, 18);
        p[1] = q;
        memset(p + 2, 16, q < 2 ? 48 : 64);
    }
    p = emit(&end, 0x71250000, 10); /* Stable picture identifiers for colocated motion. */
    for (U i = 0; i < s->refCount; i++)
        p[2 + i / 2] |= (s->ref[i].slot + 1) << (16 * (i % 2));
    p = emit(&end, 0x71000000, 17);
    p[1] = c->mbw * c->mbh - 1;
    p[2] = ((c->mbh - 1) << 16) | (c->mbw - 1);
    p[3] = (((U)c->cr & 31) << 24) | (((U)c->cb & 31) << 16);
    p[4] = 0x404 | (c->cabac << 7) | (!s->reference << 6) | (c->constrained << 5) |
           (c->direct8 << 4) | (c->transform << 3);
    p = emit(&end, 0x70030000, 26);
    p[1] = AVC_DATA;
    U offset = 0;
    for (U k = 0; k < job->count; k++) {
        s = job->part + k;
        U last = k + 1 == job->count;
        U next = last ? c->mbw * c->mbh : job->part[k + 1].firstMb;
        p = emit(&end, 0x71020000, 71);
        for (U i = 0; i < s->refCount; i++) {
            p[1 + 2 * i] = motion(s->ref[i].slot);
            p[37 + 2 * i] = p[38 + 2 * i] = s->ref[i].poc;
        }
        p[34] = motion(s->slot);
        p[69] = p[70] = s->poc;
        for (U list = 0; list < 2; list++) {
            U n = list ? s->l1 : s->l0;
            if (!n)
                continue;
            p = emit(&end, 0x71040000, 10);
            p[1] = list;
            B *idx = (B *)(p + 2);
            memset(idx, 255, 32);
            for (U j = 0; j < n; j++) {
                /* B list 0 starts with older anchors. List 1 starts with the
             * sole future anchor, followed by those older anchors. */
                U ref = s->kind == 1 && !list ? (j + 1) % s->refCount : j;
                idx[j] = (B)(32 | (ref << 1));
            }
        }
        p = emit(&end, 0x71030000, 11);
        p[1] = s->kind;
        p[2] = (s->l1 << 24) | (s->l0 << 16);
        p[3] = (s->spatial << 29) | (s->filter << 27) | (s->cabacInit << 24) | (s->qp << 16) |
               (((U)s->beta & 15) << 8) | ((U)s->alpha & 15);
        p[4] = (s->firstMb / c->mbw << 24) | (s->firstMb % c->mbw << 16) | s->firstMb;
        p[5] = (next / c->mbw << 16) | (next % c->mbw);
        p[6] = last << 19;
        p = emit(&end, 0x71280000, 6); /* BSD_OBJECT, including the NAL byte */
        p[1] = s->size;
        p[2] = offset;
        p[4] = ((s->headerBits >> 3) << 16) | 0x80 | (last << 3) | (s->headerBits & 7);
        offset += s->size;
    }
    *end++ = 0x05000000; /* MI_BATCH_BUFFER_END */
    return (U)(end - out);
}

/* Gen9 legacy Y tiling. Each 4 KiB tile is eight 16-byte columns,
 * each 32 rows high. Read only visible pixels, excluding the 1088-line pad. */
static U tile(U x, U y, U pitch)
{
    return (y & ~31u) * pitch + (x & ~127u) * 32 + ((x & 127u) >> 4) * 512 + (y & 31u) * 16 +
           (x & 15);
}

void AvcUnpack(const AvcConfig *c, const B *src, B *dst)
{
    U pitch = AvcStride(c), w = c->width, h = c->height;
    for (U y = 0; y < h; y++)
        for (U x = 0; x < w; x += 16) {
            const B *in = src + tile(x, y, pitch);
            B *out = dst + y * w + x;
            if (w - x >= 16)
                _mm_storeu_si128((__m128i *)out, _mm_loadu_si128((const __m128i *)in));
            else
                memcpy(out, in, w - x);
        }
    B *u = dst + w * h, *v = u + w * h / 4;
    src += pitch * AvcRows(c);
    for (U y = 0; y < h / 2; y++)
        for (U x = 0; x < w; x += 16) {
            const B *uv = src + tile(x, y, pitch);
            if (w - x >= 16) {
                __m128i pairs = _mm_loadu_si128((const __m128i *)uv);
                __m128i cb = _mm_and_si128(pairs, _mm_set1_epi16(255));
                __m128i cr = _mm_srli_epi16(pairs, 8);
                _mm_storel_epi64((__m128i *)u, _mm_packus_epi16(cb, cb));
                _mm_storel_epi64((__m128i *)v, _mm_packus_epi16(cr, cr));
                u += 8;
                v += 8;
                continue;
            }
            for (U k = 0; x + k < w; k += 2) {
                *u++ = uv[k];
                *v++ = uv[k + 1];
            }
        }
}
