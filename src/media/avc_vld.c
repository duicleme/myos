#include "avc_vld.h"
#include <string.h>
typedef unsigned U;
typedef unsigned char B;

/* Decode only the header RBSP. The original escaped NAL goes unchanged to BSD. */
typedef struct {
    B buf[256];
    U pos, limit, bad;
} Reader;

static Reader header(const B *nal, U n)
{
    Reader r = {0};
    U count = 0, zeros = 0;
    for (U i = 1; i < n && count < sizeof r.buf; ++i) {
        if (zeros == 2 && nal[i] == 3) {
            if (i + 1 >= n || nal[i + 1] > 3)
                r.bad = 1;
            zeros = 0;
            continue;
        }
        zeros = nal[i] ? 0 : zeros + 1;
        r.buf[count++] = nal[i];
    }
    r.limit = count * 8;
    return r;
}

static U bits(Reader *r, U n)
{
    if (n > 24 || n > r->limit - r->pos) {
        r->bad = 1;
        return 0;
    }
    U v = 0;
    while (n--) {
        U i = r->pos++;
        v = (v << 1) | ((r->buf[i / 8] >> (7 - i % 8)) & 1);
    }
    return v;
}

static U ue(Reader *r)
{
    U n = 0;
    while (!bits(r, 1)) {
        if (r->bad || ++n > 20) {
            r->bad = 1;
            return 0;
        }
    }
    return (1u << n) - 1 + bits(r, n);
}

static int se(Reader *r)
{
    int v = (int)ue(r);
    return v & 1 ? (v + 1) / 2 : -v / 2;
}

static void colorInfo(Reader *r, AvcConfig *c)
{
    if (bits(r, 1) && bits(r, 8) == 255) {
        bits(r, 16);
        bits(r, 16);
    }
    if (bits(r, 1))
        bits(r, 1);
    if (bits(r, 1)) {
        bits(r, 3);
        c->fullRange = bits(r, 1);
        if (bits(r, 1)) {
            bits(r, 16);
            c->matrix = bits(r, 8);
        }
    }
}

int AvcParameters(AvcConfig *c, const B *s, U ns, const B *p, U np)
{
    memset(c, 0, sizeof *c);
    if (!s || !p || ns < 4 || np < 2 || ns > 256 || np > 256 || (s[0] & 159) != 7 ||
        (p[0] & 159) != 8)
        return 0;
    Reader r = header(s, ns);
    U profile = bits(&r, 8);
    bits(&r, 16);
    c->sps = ue(&r);
    if (profile == 100) {
        if (ue(&r) != 1 || ue(&r) || ue(&r) || bits(&r, 2))
            return 0;
    } else if (profile != 66 && profile != 77)
        return 0;
    c->frameBits = 4 + ue(&r);
    U order = ue(&r);
    if (!order)
        c->pocBits = 4 + ue(&r);
    else if (order != 2)
        return 0;
    c->maxRefs = ue(&r);
    if (c->sps > 31 || c->frameBits > 16 || c->pocBits > 16 || c->maxRefs > AVC_REFS || bits(&r, 1))
        return 0;
    c->mbw = ue(&r) + 1;
    c->mbh = ue(&r) + 1;
    if (c->mbw > 120 || c->mbh > 68 || !bits(&r, 1))
        return 0;
    c->direct8 = bits(&r, 1);
    c->width = c->mbw * 16;
    c->height = c->mbh * 16;
    if (bits(&r, 1)) {
        if (ue(&r))
            return 0;
        U right = 2 * ue(&r);
        if (ue(&r))
            return 0;
        U bottom = 2 * ue(&r);
        if (right >= c->width || bottom >= c->height)
            return 0;
        c->width -= right;
        c->height -= bottom;
    }
    if (bits(&r, 1))
        colorInfo(&r, c);
    if (r.bad)
        return 0;
    r = header(p, np);
    c->pps = ue(&r);
    if (c->pps > 255 || ue(&r) != c->sps)
        return 0;
    c->cabac = bits(&r, 1);
    if (bits(&r, 1) || ue(&r))
        return 0;
    c->defaultL0 = ue(&r) + 1;
    c->defaultL1 = ue(&r) + 1;
    if (c->defaultL0 > 32 || c->defaultL1 > 32 || bits(&r, 3))
        return 0;
    c->initialQp = 26 + se(&r);
    se(&r);
    c->cr = c->cb = se(&r);
    c->deblock = bits(&r, 1);
    c->constrained = bits(&r, 1);
    if (bits(&r, 1))
        return 0;
    U last = r.limit;
    while (last && !(r.buf[(last - 1) / 8] & (128u >> ((last - 1) % 8))))
        --last;
    if (r.pos + 1 < last) {
        c->transform = bits(&r, 1);
        if (bits(&r, 1))
            return 0;
        c->cr = se(&r);
    }
    return !r.bad && r.pos + 1 == last && c->initialQp >= 0 && c->initialQp <= 51 && c->cb >= -12 &&
           c->cb <= 12 && c->cr >= -12 && c->cr <= 12;
}

static int sliceHeader(const AvcConfig *c, AvcDpb *dp, AvcSlice *s, U held)
{
    Reader r = header(s->bytes, s->size);
    s->firstMb = ue(&r);
    if (s->firstMb >= c->mbw * c->mbh)
        return 0;
    U kind = ue(&r);
    if (kind > 9 || kind % 5 > 2 || ue(&r) != c->pps)
        return 0;
    s->kind = kind % 5;
    s->frame = bits(&r, c->frameBits);
    s->idr = (s->bytes[0] & 31) == 5;
    s->reference = !!(s->bytes[0] & 96);
    if (s->idr) {
        s->idrId = ue(&r);
        if (s->frame || !s->reference || s->kind != 2 || s->idrId > 65535)
            return 0;
        memset(dp, 0, sizeof *dp);
    } else if (!dp->count ||
               (s->reference && s->frame != ((dp->number + 1) & ((1u << c->frameBits) - 1))))
        return 0;
    if (c->pocBits) {
        U lsb = bits(&r, c->pocBits), wrap = 1u << c->pocBits;
        U base = dp->pocBase;
        if (dp->previousPoc >= lsb + wrap / 2)
            base += wrap;
        else if (lsb > dp->previousPoc + wrap / 2)
            base -= wrap;
        s->poc = base + lsb;
        if (s->reference) {
            dp->previousPoc = lsb;
            dp->pocBase = base;
        }
    } else {
        if (s->kind == 1 || !s->reference)
            return 0;
        s->poc = s->idr ? 0 : dp->ref[0].poc + 2;
    }
    if (s->kind == 1)
        s->spatial = bits(&r, 1);
    if (s->kind != 2) {
        U over = bits(&r, 1);
        s->l0 = over ? ue(&r) + 1 : c->defaultL0;
        if (s->kind == 1)
            s->l1 = over ? ue(&r) + 1 : c->defaultL1;
        if (s->l0 > dp->count || s->l1 > dp->count || bits(&r, 1) || (s->l1 && bits(&r, 1)))
            return 0;
        /* Support default short-term lists, with B pictures between two anchors. */
        if (s->l1 &&
            (s->reference || dp->count < 2 || dp->ref[1].poc >= s->poc || dp->ref[0].poc <= s->poc))
            return 0;
    }
    if (s->reference && bits(&r, s->idr ? 2 : 1))
        return 0; /* long-term or adaptive marking */
    if (c->cabac && s->kind != 2)
        s->cabacInit = ue(&r);
    s->qp = (U)(c->initialQp + se(&r));
    if (c->deblock) {
        s->filter = ue(&r);
        if (s->filter != 1) {
            s->alpha = se(&r);
            s->beta = se(&r);
        }
    }
    if (r.bad || s->qp > 51 || s->cabacInit > 2 || s->filter > 2 || s->alpha < -6 || s->alpha > 6 ||
        s->beta < -6 || s->beta > 6)
        return 0;
    s->headerBits = 8 + r.pos;
    if (c->cabac)
        s->headerBits = (s->headerBits + 7) & ~7u;
    if (s->headerBits >= s->size * 8)
        return 0;
    s->refCount = dp->count;
    for (U i = 0; i < dp->count; ++i) {
        s->ref[i] = dp->ref[i];
        held |= 1u << dp->ref[i].slot;
    }
    while (s->slot < AVC_SLOTS && (held & (1u << s->slot)))
        ++s->slot;
    if (s->slot >= AVC_SLOTS)
        return 0;
    if (s->reference && c->maxRefs) {
        if (dp->count && s->poc <= dp->ref[0].poc)
            return 0;
        for (U i = c->maxRefs - 1; i > 0; --i)
            dp->ref[i] = dp->ref[i - 1];
        dp->ref[0] = (AvcRef){s->slot, s->poc};
        if (dp->count < c->maxRefs)
            dp->count++;
        dp->number = s->frame;
    }
    return 1;
}

/* Every slice sees the same pre-picture DPB. Commit once after checking
 * all the headers, including ordered macroblock boundaries. */
int AvcPicture(const AvcConfig *c, AvcDpb *dp, AvcJob *job, const B *p, U n, U length, U held)
{
    if (!length || length > 4 || !p || !c->mbw || !c->mbh || c->maxRefs > AVC_REFS ||
        dp->count > c->maxRefs)
        return 0;
    job->count = 0;
    U total = 0;
    AvcDpb next = *dp;
    while (n) {
        if (n < length)
            return 0;
        U size = 0;
        for (U i = 0; i < length; i++)
            size = (size << 8) | *p++;
        n -= length;
        if (!size || size > n || (*p & 128))
            return 0;
        U t = *p & 31;
        if (t == 1 || t == 5) {
            if (job->count >= AVC_SLICES || size > AVC_MAX_NAL - total)
                return 0;
            AvcSlice *s = job->part + job->count;
            *s = (AvcSlice){0};
            s->bytes = p;
            s->size = size;
            total += size;
            next = *dp;
            if (!sliceHeader(c, &next, s, held))
                return 0;
            if (!job->count) {
                if (s->firstMb)
                    return 0;
            } else {
                const AvcSlice *first = &job->part[0];
                if (s->firstMb <= job->part[job->count - 1].firstMb || s->frame != first->frame ||
                    s->poc != first->poc || s->reference != first->reference ||
                    s->idr != first->idr || s->idrId != first->idrId || s->kind != first->kind ||
                    s->filter != first->filter || s->slot != first->slot)
                    return 0;
            }
            job->count++;
        } else if (t != 6 && t != 9 && t != 12)
            return 0;
        n -= size;
        p += size;
    }
    if (!job->count)
        return 0;
    *dp = next;
    return 1;
}
