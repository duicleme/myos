#include "editor_limits.h"
#include "utf8.h"
#include "myos_text.h"
#include "fat32.h"

typedef unsigned int U32;
typedef unsigned long long U64;
static unsigned char buf[4096];

static U32 readLe16(unsigned char *p)
{
    return p[0] | ((U32)p[1] << 8);
}

static U32 readLe32(unsigned char *p)
{
    return readLe16(p) | (readLe16(p + 2) << 16);
}

static U64 readLe64(unsigned char *p)
{
    return readLe32(p) | ((U64)readLe32(p + 4) << 32);
}

typedef struct {
    FatRead read;
    U32 sectorSize, sectorsPerCluster, clusters, fatSectors;
    U64 base, first, fatStart;
} Volume;

static unsigned char data[4096];

static int validCluster(Volume *v, U32 c)
{
    return c >= 2 && c - 2 < v->clusters;
}

static U64 clusterLba(Volume *v, U32 c)
{
    return v->base + v->first + (U64)(c - 2) * v->sectorsPerCluster;
}

/* 1 = next cluster, 0 = end, -1 = invalid or I/O error. */
static int nextCluster(Volume *v, U32 c, U32 *out)
{
    U64 offset = (U64)c * 4;
    U32 n;
    if (!validCluster(v, c) || offset / v->sectorSize >= v->fatSectors ||
        !v->read(v->fatStart + offset / v->sectorSize, data))
        return -1;
    n = readLe32(data + offset % v->sectorSize) & 0x0fffffffu;
    if (n >= 0x0ffffff8u)
        return 0;
    if (!validCluster(v, n) || n >= 0x0ffffff0u)
        return -1;
    *out = n;
    return 1;
}

#include "fat32_volume.inc"

/* Mounted MyOS FAT32 volume with VFAT directory records. */
static Volume volume;
static FatWrite writeSector;
static U32 cwd;
static int mounted;
static unsigned char sectorBuffer[512];

static int saveSector(U64 l)
{
    return writeSector(l, sectorBuffer);
}

static int readFatEntry(U32 c, U32 *n)
{
    if (!validCluster(&volume, c) || !volume.read(volume.fatStart + c / 128, sectorBuffer))
        return 0;
    *n = readLe32(sectorBuffer + 4 * (c % 128)) & 0xfffffff;
    return 1;
}

static int writeFatEntry(U32 c, U32 n)
{
    for (U32 i = 0; i < 2; i++) {
        U64 l = volume.base + (i ? 7 : 1);
        if (!volume.read(l, sectorBuffer) || readLe32(sectorBuffer) != 0x41615252 ||
            readLe32(sectorBuffer + 484) != 0x61417272)
            return 0;
        writeLe32(sectorBuffer + 488, 0xffffffff);
        writeLe32(sectorBuffer + 492, 0xffffffff);
        if (!saveSector(l))
            return 0;
    }
    for (U32 i = 0; i < 2; i++) {
        U64 l = volume.fatStart + (U64)i * volume.fatSectors + c / 128;
        if (!volume.read(l, sectorBuffer))
            return 0;
        writeLe32(sectorBuffer + 4 * (c % 128),
                  (readLe32(sectorBuffer + 4 * (c % 128)) & 0xf0000000) | n);
        if (!saveSector(l))
            return 0;
    }
    return 1;
}

static U32 allocationHint;

static int allocateCluster(U32 *out, int clear)
{
    for (U32 z = 0; z < volume.fatSectors; z++) {
        U32 i = (allocationHint + z) % volume.fatSectors;
        if (!volume.read(volume.fatStart + i, buf) ||
            !volume.read(volume.fatStart + volume.fatSectors + i, data))
            return 0;
        for (U32 j = 0; j < 128; j++) {
            U32 c = i * 128 + j;
            if (c >= 3 && validCluster(&volume, c) && !(readLe32(buf + j * 4) & 0xfffffff) &&
                !(readLe32(data + j * 4) & 0xfffffff)) {
                if (!writeFatEntry(c, 0xfffffff))
                    return 0;
                if (clear) {
                    for (U32 k = 0; k < 512; k++)
                        sectorBuffer[k] = 0;
                    for (U32 k = 0; k < volume.sectorsPerCluster; k++)
                        if (!saveSector(clusterLba(&volume, c) + k)) {
                            writeFatEntry(c, 0);
                            return 0;
                        }
                }
                allocationHint = i;
                *out = c;
                return 1;
            }
        }
    }
    return 0;
}

static int releaseChain(U32 c)
{
    for (U32 i = 0; c && i < volume.clusters; i++) {
        U32 n;
        if (c < 3 || !readFatEntry(c, &n) || !writeFatEntry(c, 0))
            return 0;
        if (n >= 0xffffff8)
            return 1;
        c = n;
    }
    return c == 0;
}

int FatShellMount(FatRead r, FatWrite wr, U32 s, U64 count)
{
    U32 b, t, f, p;
    mounted = 0;
    if (s != 512 || !r(0, sectorBuffer) || readLe16(sectorBuffer + 510) != 0xaa55 ||
        sectorBuffer[450] != 0x0c)
        return 0;
    b = readLe32(sectorBuffer + 454);
    t = readLe32(sectorBuffer + 458);
    if (b != 2048 || !t || (U64)b + t > count || !r(b, sectorBuffer))
        return 0;
    f = readLe32(sectorBuffer + 36);
    p = sectorBuffer[13];
    if (readLe16(sectorBuffer + 510) != 0xaa55 || readLe16(sectorBuffer + 11) != 512 ||
        readLe16(sectorBuffer + 14) != 32 || sectorBuffer[16] != 2 || readLe16(sectorBuffer + 40) ||
        readLe16(sectorBuffer + 42) || readLe32(sectorBuffer + 44) != 2 ||
        readLe32(sectorBuffer + 67) != 0x12341200 || readLe32(sectorBuffer + 32) != t || !p ||
        p > 128 || (p & (p - 1)) || !f || 32 + 2ULL * f >= t)
        return 0;
    volume.read = r;
    volume.sectorSize = 512;
    volume.sectorsPerCluster = p;
    volume.fatSectors = f;
    volume.base = b;
    volume.fatStart = b + 32;
    volume.first = 32 + 2ULL * f;
    volume.clusters = (U32)((t - volume.first) / p);
    if (volume.clusters < 65525 || volume.clusters > 0xfffffee ||
        (U64)f * 128 < volume.clusters + 2ULL)
        return 0;
    allocationHint = 0;
    writeSector = wr;
    cwd = 2;
    mounted = 1;
    return 1;
}

static int encodeShortName(const char *s, unsigned char *n)
{
    U32 i = 0, j = 0;
    for (U32 k = 0; k < 11; k++)
        n[k] = ' ';
    if (TextEqual(s, ".") || TextEqual(s, "..")) {
        n[0] = '.';
        if (s[1])
            n[1] = '.';
        return 1;
    }
    while (*s && *s != '.') {
        char c = *s++;
        if (i == 8 || !((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-'))
            return 0;
        n[i++] = (unsigned char)c;
    }
    if (!i)
        return 0;
    if (*s == '.') {
        s++;
        while (*s) {
            char c = *s++;
            if (j == 3 ||
                !((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-'))
                return 0;
            n[8 + j++] = (unsigned char)c;
        }
        if (!j)
            return 0;
    }
    return 1;
}

typedef struct {
    U64 lba;
    U32 offset;
} Slot;

typedef struct {
    U64 lba;
    U32 offset, cluster, size, parentDir, firstSlot;
    unsigned char attr;
} Entry;

typedef struct {
    U32 cluster, sector, index, steps;
    int end;
} Cursor;

static int advance(Cursor *it, Slot *s, int grow)
{
    if (it->index >= 65536)
        return grow ? -1 : 0;
    if (it->sector == volume.sectorsPerCluster) {
        U32 n;
        int r = nextCluster(&volume, it->cluster, &n);
        if (r < 0 || ++it->steps >= volume.clusters)
            return -1;
        if (!r) {
            if (!grow)
                return 0;
            if (!allocateCluster(&n, 1))
                return -1;
            if (!writeFatEntry(it->cluster, n)) {
                releaseChain(n);
                return -1;
            }
        }
        it->cluster = n;
        it->sector = 0;
    }
    if (!validCluster(&volume, it->cluster))
        return -1;
    s->lba = clusterLba(&volume, it->cluster) + it->sector;
    s->offset = 32 * (it->index++ % 16);
    if (!(it->index % 16))
        it->sector++;
    return 1;
}

static unsigned upper(unsigned x)
{
    return x >= 'a' && x <= 'z' ? x - 32 : x;
}

static int sameName(const char *a, const char *b)
{
    while (*a && upper((unsigned char)*a) == upper((unsigned char)*b)) {
        a++;
        b++;
    }
    return *a == *b;
}

static int validName(const char *s, unsigned char *n)
{
    U32 i = 0;
    while (s[i]) {
        if (i >= 255 || s[i] < 32 || s[i] > 126)
            return 0;
        for (const char *q = "\"*/:<>?\\|"; *q; q++)
            if (*q == s[i])
                return 0;
        n[i] = (unsigned char)s[i];
        i++;
    }
    n[i] = 0;
    return i && s[i - 1] != ' ' && (s[i - 1] != '.' || TextEqual(s, ".") || TextEqual(s, ".."));
}

static unsigned checksum(const unsigned char *p)
{
    unsigned v = 0;
    for (int i = 0; i < 11; i++)
        v = (((v & 1) << 7) + (v >> 1) + p[i]) & 255;
    return v;
}

static const int longNameOffsets[13] = {1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30};

static void decodeShortName(const unsigned char *p, char *out)
{
    for (int i = 0; i < 11; i++)
        if (p[i] != ' ') {
            if (i == 8)
                *out++ = '.';
            *out++ = (char)p[i];
        }
    *out = 0;
}

// Consume a complete VFAT record, even across sector and cluster boundaries.
typedef struct {
    Cursor position;
    unsigned char bytes[512];
} DirectoryScan;

static int record(DirectoryScan *reader, Entry *e, char *name, char *alias)
{
    Cursor *it = &reader->position;
    Slot s;
    unsigned seq = 0, sum = 0, count = 0;
    char text[261];
    int ascii = 1;
    for (;;) {
        int r = advance(it, &s, 0);
        if (r <= 0)
            return r;
        // advance() returns consecutive 32-byte slots beginning at offset zero.
        // Keep this sector only until the next sector boundary or end of scan.
        if (!s.offset && !volume.read(s.lba, reader->bytes))
            return -1;
        unsigned char *p = reader->bytes + s.offset;
        if (!*p)
            return 0;
        if (*p == 0xe5) {
            count = 0;
            continue;
        }
        if (p[11] == 15) {
            if ((*p & 0x40) && *p >= 65 && *p <= 84) {
                count = seq = *p - 64;
                sum = p[13];
                text[count * 13] = 0;
                ascii = 1;
            }
            if (!count || !seq || *p != (seq | (seq == count ? 64u : 0u)) || sum != p[13] ||
                p[12] || readLe16(p + 26)) {
                count = 0;
                continue;
            }
            seq--;
            for (int i = 0; i < 13; i++) {
                unsigned ch = readLe16(p + longNameOffsets[i]);
                if (ch == 65535)
                    ch = 0;
                if (ch && (ch < 32 || ch > 126 || ch == '/' || ch == '"'))
                    ascii = 0;
                text[seq * 13 + i] = (char)ch;
            }
            continue;
        }
        if (p[11] & 8) {
            count = 0;
            continue;
        }
        if (seq || sum != checksum(p))
            count = 0;
        decodeShortName(p, alias);
        const char *t = count && ascii && *text && (count < 20 || !text[255]) ? text : alias;
        while ((*name++ = *t++) != 0) {
        }
        e->lba = s.lba;
        e->offset = s.offset;
        e->firstSlot = it->index - 1 - count;
        e->attr = p[11];
        e->cluster = ((readLe16(p + 20) << 16) | readLe16(p + 26)) & 0xfffffff;
        e->size = readLe32(p + 28);
        return 1;
    }
}

// Returns 1 for a match, 0 for a missing entry, -1 for an I/O failure.
// The insertion slot carries the parent directory until publish chooses free VFAT slots.
static int lookupEntry(U32 dir, const unsigned char *name, Entry *e, Entry *available, LogLine log)
{
    DirectoryScan it = {{dir}};
    char text[258], alias[13];
    int r;
    available->parentDir = dir;
    available->lba = 0;
    e->parentDir = dir;
    while ((r = record(&it, e, text + 2, alias)) == 1) {
        if (log) {
            text[0] = (e->attr & 16) ? 'D' : 'F';
            text[1] = ' ';
            log(text);
        }
        if (name && (sameName((const char *)name, text + 2) || sameName((const char *)name, alias)))
            return 1;
    }
    return r;
}

static int erase(Entry *e)
{
    Cursor it = {e->parentDir};
    Slot s;
    if (!volume.read(e->lba, sectorBuffer))
        return 0;
    sectorBuffer[e->offset] = 0xe5;
    if (!saveSector(e->lba))
        return 0;
    while (advance(&it, &s, 0) == 1) {
        if (s.lba == e->lba && s.offset == e->offset)
            return 1;
        if (it.index <= e->firstSlot)
            continue;
        if (!volume.read(s.lba, sectorBuffer) || sectorBuffer[s.offset + 11] != 15)
            return 0;
        sectorBuffer[s.offset] = 0xe5;
        if (!saveSector(s.lba))
            return 0;
    }
    return 0;
}

static int makeAlias(U32 dir, const char *name, unsigned char *raw)
{
    int dot = 0, len = 0;
    while (name[len]) {
        if (name[len] == '.')
            dot = len;
        len++;
    }
    for (int serial = 1; serial < 1000000; serial++) {
        int j = 0, k = 7;
        char alias[13];
        Entry e, f;
        for (int i = 0; i < 11; i++)
            raw[i] = ' ';
        for (int n = serial; n; n /= 10)
            raw[k--] = (unsigned char)('0' + n % 10);
        raw[k] = '~';
        for (int i = 0; i < (dot ? dot : len) && j < k; i++) {
            unsigned c = upper((unsigned char)name[i]);
            if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))
                raw[j++] = (unsigned char)c;
        }
        if (!j)
            raw[j++] = '_';
        while (j < k)
            raw[j++] = '_';
        if (dot)
            for (int i = 0; i < 3 && name[dot + 1 + i]; i++) {
                unsigned c = upper((unsigned char)name[dot + 1 + i]);
                raw[8 + i] =
                    (unsigned char)(((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) ? c : '_');
            }
        decodeShortName(raw, alias);
        int r = lookupEntry(dir, (unsigned char *)alias, &e, &f, 0);
        if (r <= 0)
            return !r;
    }
    return 0;
}

static void makeEntry(unsigned char *p, const unsigned char *n, U32 c, U32 size, unsigned char attr)
{
    for (U32 i = 0; i < 32; i++)
        p[i] = 0;
    for (U32 i = 0; i < 11; i++)
        p[i] = n[i];
    p[11] = attr;
    writeLe16(p + 16, 0x21);
    writeLe16(p + 18, 0x21);
    writeLe16(p + 24, 0x21);
    writeLe16(p + 20, c >> 16);
    writeLe16(p + 26, c);
    writeLe32(p + 28, size);
}

static int publish(Entry *e, const unsigned char *n, U32 c, U32 size, unsigned char attr)
{
    if (e->lba) {
        if (!volume.read(e->lba, sectorBuffer))
            return 0;
        unsigned char *p = sectorBuffer + e->offset;
        writeLe16(p + 20, c >> 16);
        writeLe16(p + 26, c);
        writeLe32(p + 28, size);
        return saveSector(e->lba);
    }
    unsigned char raw[11];
    U32 len = 0, parts = 0, run = 0;
    while (n[len])
        len++;
    if (!encodeShortName((const char *)n, raw)) {
        if (!makeAlias(e->parentDir, (const char *)n, raw))
            return 0;
        parts = (len + 12) / 13;
    }
    Cursor it = {e->parentDir};
    Slot slots[21];
    while (run <= parts) {
        Slot s;
        if (advance(&it, &s, 1) != 1 || !volume.read(s.lba, sectorBuffer))
            return 0;
        if (!sectorBuffer[s.offset])
            it.end = 1;
        if (it.end || sectorBuffer[s.offset] == 0xe5)
            slots[run++] = s;
        else
            run = 0;
    }
    if (it.end && it.index < 65536) {
        Slot s;
        int r = advance(&it, &s, 0);
        if (r < 0)
            return 0;
        if (r) {
            if (!volume.read(s.lba, sectorBuffer))
                return 0;
            sectorBuffer[s.offset] = 0;
            if (!saveSector(s.lba))
                return 0;
        }
    }
    for (U32 i = 0; i <= parts; i++) {
        Slot s = slots[i];
        if (!volume.read(s.lba, sectorBuffer))
            return 0;
        unsigned char *p = sectorBuffer + s.offset;
        if (i == parts)
            makeEntry(p, raw, c, size, attr);
        else {
            p[0] = (unsigned char)((parts - i) | (i ? 0 : 64));
            p[11] = 15;
            p[12] = 0;
            p[13] = (unsigned char)checksum(raw);
            writeLe16(p + 26, 0);
            for (U32 j = 0; j < 13; j++) {
                U32 k = (parts - i - 1) * 13 + j;
                writeLe16(p + longNameOffsets[j], k < len ? n[k] : k == len ? 0 : 65535);
            }
        }
        if (!saveSector(s.lba))
            return 0;
    }
    return 1;
}

static int relocate(Entry *e, Entry *h, const unsigned char *n)
{
    if (!publish(h, n, e->cluster, e->size, e->attr))
        return 0;
    return erase(e);
}

// Stage one sector at a time. Never unlink the old chain before commit.
static int stream(Entry *e, const unsigned char *n, const Entry *src, const char *tail, U32 extra,
                  int repeat)
{
    U32 first = 0, last = 0, old = src ? src->size : 0, from = src ? src->cluster : 0, at = 0;
    U32 size = old + extra;
    unsigned char check[512];
    if (size < old || (U64)size > (U64)volume.clusters * volume.sectorsPerCluster * 512)
        return 0;
    while (at < size) {
        U32 c;
        if (!allocateCluster(&c, 0))
            goto fail;
        if (last && !writeFatEntry(last, c)) {
            releaseChain(c);
            goto fail;
        }
        if (!first)
            first = c;
        last = c;
        int reading = at < old;
        for (U32 i = 0; i < volume.sectorsPerCluster && at < size; i++) {
            U64 l = clusterLba(&volume, c) + i;
            if (at < old && (!validCluster(&volume, from) ||
                             !volume.read(clusterLba(&volume, from) + i, sectorBuffer)))
                goto fail;
            for (U32 j = 0; j < 512; j++) {
                if (at == size) {
                    sectorBuffer[j] = 0;
                    continue;
                }
                if (at >= old)
                    sectorBuffer[j] =
                        repeat ? (unsigned char)('A' + at % 26) : (unsigned char)tail[at - old];
                at++;
            }
            if (!saveSector(l) || !volume.read(l, check))
                goto fail;
            for (int j = 0; j < 512; j++)
                if (sectorBuffer[j] != check[j])
                    goto fail;
        }
        if (reading && nextCluster(&volume, from, &from) != (at < old))
            goto fail;
    }
    if (publish(e, n, first, size, 32))
        return 1;
fail:
    releaseChain(first);
    return 0;
}

static int writeNew(Entry *e, const unsigned char *n, const char *text, U32 size, int repeat)
{
    return stream(e, n, 0, text, size, repeat);
}

static int bigSize(char *p, U32 *out)
{
    U64 v = 0;
    if (!*p) {
        *out = volume.sectorsPerCluster * 512 + 17;
        return 1;
    }
    if (*p < '0' || *p > '9')
        return 0;
    while (*p >= '0' && *p <= '9') {
        v = v * 10 + (*p++ - '0');
        if (v > 0xffffffffULL)
            return 0;
    }
    if (sameName(p, "K"))
        v *= 1024;
    else if (sameName(p, "M"))
        v *= 1048576;
    else if (sameName(p, "G"))
        v *= 1073741824;
    else if (*p)
        return 0;
    if (v > 0xffffffffULL)
        return 0;
    *out = (U32)v;
    return 1;
}

static int showFile(Entry *e, LogLine log)
{
    U32 left = e->size, c = e->cluster, steps = 0, k = 0;
    char line[41];
    while (left) {
        if (!validCluster(&volume, c) || ++steps > volume.clusters)
            return 0;
        for (U32 i = 0; i < volume.sectorsPerCluster && left; i++) {
            if (!volume.read(clusterLba(&volume, c) + i, sectorBuffer))
                return 0;
            for (U32 j = 0; j < 512 && left; j++, left--) {
                unsigned char ch = sectorBuffer[j];
                if (ch == '\n' || k == 40) {
                    line[k] = 0;
                    log(line);
                    k = 0;
                }
                if (ch != '\n' && ch != '\r')
                    line[k++] = (ch >= 32 && ch < 127) ? (char)ch : '.';
            }
        }
        int r = nextCluster(&volume, c, &c);
        if (left ? r != 1 : r != 0)
            return 0;
    }
    if (k) {
        line[k] = 0;
        log(line);
    }
    return 1;
}

static char *nextArgument(char **p)
{
    char *s = *p;
    while (*s == ' ')
        s++;
    char *a = s;
    int quoted = *s == 34;
    if (quoted)
        a = ++s;
    while (*s && *s != (quoted ? 34 : ' '))
        s++;
    if (quoted && (!*s || (s[1] && s[1] != ' '))) {
        *p = s;
        return (char *)"?";
    }
    if (*s)
        *s++ = 0;
    if (quoted && *s == ' ')
        s++;
    *p = s;
    return a;
}

/* Staging is only for the text editor, ELF loader and small self-tests. */
#define FILE_LIMIT ED_MAX
static unsigned char stage[FILE_LIMIT];

static int loadStage(Entry *e)
{
    U32 left = e->size, c = e->cluster, pos = 0;
    if (left > FILE_LIMIT)
        return 0;
    if (!left)
        return c == 0;
    while (left) {
        if (!validCluster(&volume, c))
            return 0;
        for (U32 i = 0; i < volume.sectorsPerCluster && left; i++) {
            if (!volume.read(clusterLba(&volume, c) + i, sectorBuffer))
                return 0;
            for (U32 j = 0; j < 512 && left; j++, left--)
                stage[pos++] = sectorBuffer[j];
        }
        int r = nextCluster(&volume, c, &c);
        if (left ? r != 1 : r != 0)
            return 0;
    }
    return 1;
}

/* Resolve directory components without changing cwd or the input string. */
static int walk(U32 *dir, const char *part)
{
    Entry e, f;
    unsigned char n[256];
    if (TextEqual(part, "."))
        return 1;
    if (TextEqual(part, "..") && *dir == 2)
        return 1;
    if (!validName(part, n) || lookupEntry(*dir, n, &e, &f, 0) != 1 || !(e.attr & 16))
        return 0;
    *dir = e.cluster ? e.cluster : 2;
    return validCluster(&volume, *dir);
}

static int parsePath(const char *p, U32 *dir, unsigned char *name, int directory)
{
    char part[256];
    *dir = cwd;
    if (*p == '/') {
        *dir = 2;
        p++;
    }
    while (*p) {
        U32 k = 0;
        while (*p && *p != '/') {
            if (k == 255)
                return 0;
            part[k++] = *p++;
        }
        part[k] = 0;
        if (!*p && !directory)
            return validName(part, name) && name[0] != '.';
        if (k && !walk(dir, part))
            return 0;
        while (*p == '/')
            p++;
    }
    return directory;
}

static int resolve(const char *p, U32 *dir, unsigned char *name)
{
    return parsePath(p, dir, name, 0);
}

static int directoryPath(const char *p, U32 *dir)
{
    unsigned char n[256];
    return parsePath(p, dir, n, 1);
}

static int destination(const char *p, U32 *dir, unsigned char *name, const unsigned char *source)
{
    if (!*p)
        return 0;
    if (directoryPath(p, dir)) {
        for (U32 i = 0; (name[i] = source[i]) != 0; i++) {
        }
        return 1;
    }
    return resolve(p, dir, name);
}

static int containsCwd(U32 target)
{
    U32 c = cwd;
    for (U32 i = 0; i < volume.clusters; i++) {
        if (c == target)
            return 1;
        if (c == 2)
            return 0;
        if (!walk(&c, ".."))
            return 1;
    }
    return 1;
}

static int pathOf(U32 c, char *out, U32 depth)
{
    if (c == 2) {
        out[0] = '/';
        out[1] = 0;
        return 1;
    }
    U32 parent = c;
    if (depth >= 32 || !walk(&parent, "..") || !pathOf(parent, out, depth + 1))
        return 0;
    DirectoryScan it = {{parent}};
    Entry e;
    char name[256], alias[13];
    while (record(&it, &e, name, alias) == 1) {
        if (e.cluster != c || !(e.attr & 16) || alias[0] == '.')
            continue;
        unsigned k = 0;
        while (out[k])
            k++;
        if (k > 1)
            out[k++] = '/';
        for (int i = 0; name[i]; i++) {
            if (k >= 1023)
                return 0;
            out[k++] = name[i];
        }
        out[k] = 0;
        return 1;
    }
    return 0;
}

static int tree(U32 dir, U32 depth, LogLine log)
{
    if (depth >= 32)
        return 0;
    DirectoryScan it = {{dir}};
    Entry e;
    char line[290], alias[13];
    int r;
    for (U32 j = 0; j < depth; j++)
        line[j] = ' ';
    while ((r = record(&it, &e, line + depth + 2, alias)) == 1) {
        if (alias[0] == '.')
            continue;
        line[depth] = (e.attr & 16) ? 'D' : 'F';
        line[depth + 1] = ' ';
        log(line);
        if ((e.attr & 16) && !tree(e.cluster, depth + 1, log))
            return 0;
    }
    return !r;
}

static int emptyFolder(U32 c)
{
    DirectoryScan it = {{c}};
    Entry e;
    char name[256], alias[13];
    int r;
    while ((r = record(&it, &e, name, alias)) == 1)
        if (alias[0] != '.')
            return 0;
    return !r;
}

static int validLeafName(const char *s, unsigned char *n)
{
    return s && validName(s, n) && n[0] != '.';
}

enum { ATTR_READ_ONLY = 0x01, ATTR_VOLUME = 0x08, ATTR_DIRECTORY = 0x10 };

// The caller has already verified the destination name and its parent.
static int createDirectory(Entry *slot, const unsigned char *name)
{
    U32 cluster;
    unsigned char raw[11];
    if (!allocateCluster(&cluster, 1))
        return 0;
    for (U32 i = 0; i < 512; i++)
        sectorBuffer[i] = 0;
    encodeShortName(".", raw);
    makeEntry(sectorBuffer, raw, cluster, 0, ATTR_DIRECTORY);
    encodeShortName("..", raw);
    makeEntry(sectorBuffer + 32, raw, slot->parentDir == 2 ? 0 : slot->parentDir, 0,
              ATTR_DIRECTORY);
    if (saveSector(clusterLba(&volume, cluster)) && publish(slot, name, cluster, 0, ATTR_DIRECTORY))
        return 1;
    releaseChain(cluster);
    return 0;
}

static int sameSlot(const Entry *a, const Entry *b)
{
    return a->lba == b->lba && a->offset == b->offset;
}

static int renameEntry(Entry *source, Entry *slot, const unsigned char *oldName,
                       const unsigned char *newName)
{
    if (TextEqual((const char *)oldName, (const char *)newName))
        return 1;
    return relocate(source, slot, newName);
}

static int removeEntry(Entry *entry, int directory)
{
    if (directory) {
        if (!(entry->attr & ATTR_DIRECTORY) || entry->cluster < 3 || containsCwd(entry->cluster) ||
            !emptyFolder(entry->cluster))
            return 0;
    } else if (entry->attr & ATTR_DIRECTORY)
        return 0;
    return erase(entry) && releaseChain(entry->cluster);
}

#include "fat32_check.inc"
#include "fat32_shell.inc"

const unsigned char *ReadElf(const char *path, unsigned *size)
{
    U32 dir;
    unsigned char n[256];
    Entry e, f;
    if (!mounted || !resolve(path, &dir, n) || lookupEntry(dir, n, &e, &f, 0) != 1 ||
        (e.attr & 16) || e.size > 2 * 1024 * 1024 || !loadStage(&e))
        return 0;
    *size = e.size;
    return stage;
}

int SaveElf(const unsigned char *binary, unsigned size)
{
    U32 dir;
    unsigned char n[256];
    Entry e, f;
    if (!mounted || !writeSector || !resolve("DUSK.ELF", &dir, n) ||
        lookupEntry(dir, n, &e, &f, 0) != 0)
        return 0;
    return writeNew(&f, n, (const char *)binary, size, 0) &&
           checkFile("DUSK.ELF", (const char *)binary, size, 0);
}

int FatList(U32 dir, FatItem *out, int capacity, int *more)
{
    int count = 0;
    *more = 0;
    if (!mounted)
        return -1;
    DirectoryScan it = {{dir}};
    Entry e;
    char name[256], alias[13];
    int r;
    while ((r = record(&it, &e, name, alias)) == 1) {
        if (alias[0] == '.')
            continue;
        if (count >= capacity) {
            *more = 1;
            return count;
        }
        FatItem *a = out + count++;
        for (int k = 0; (a->name[k] = name[k]) != 0; k++) {
        }
        a->cluster = e.cluster;
        a->size = e.size;
        a->folder = (e.attr & 16) != 0;
    }
    return r < 0 ? -2 : count;
}

static int browserBefore(const FatItem *a, const FatItem *b)
{
    if (a->folder != b->folder)
        return a->folder;
    int i = 0;
    while (a->name[i] && a->name[i] == b->name[i])
        i++;
    return a->name[i] < b->name[i];
}

int FatBrowse(unsigned dir, FatItem out[FAT_BROWSER_LIMIT], int *more)
{
    int count = FatList(dir, out, FAT_BROWSER_LIMIT, more);
    for (int i = 1; i < count; i++) {
        FatItem a = out[i];
        int j = i;
        while (j > 0 && browserBefore(&a, out + j - 1)) {
            out[j] = out[j - 1];
            j--;
        }
        out[j] = a;
    }
    return count;
}

// The shell mount requires 512-byte sectors. Never follow a file chain for a preview.
int FatPreview(const FatItem *a, unsigned char *bytes)
{
    if (!mounted || a->folder)
        return -1;
    if (!a->size)
        return 0;
    if (!validCluster(&volume, a->cluster) || !volume.read(clusterLba(&volume, a->cluster), bytes))
        return -1;
    return a->size > 512 ? 512 : (int)a->size;
}

static int ftpLocked;
static U32 ftpSource;

int FatFtpBusy(void)
{
    return ftpLocked;
}

void FatFtpLock(int busy)
{
    ftpLocked = busy;
    if (!busy)
        ftpSource = 0;
}

const char *FatManage(int op, U32 dir, const FatItem *a, U32 target, const char *name)
{
    if (ftpLocked)
        return "FTP transfer active";
    Entry e = {0}, f, g, h;
    unsigned char n[256], dest[256];
    if (!mounted || !writeSector || !validCluster(&volume, dir))
        return "No volume";
    if (op != FM_NEW) {
        if (!a || !validLeafName(a->name, n) || lookupEntry(dir, n, &e, &f, 0) != 1 ||
            e.cluster != a->cluster || e.size != a->size || !!(e.attr & 16) != a->folder)
            return "Source changed";
        if (e.attr & 1)
            return "Read only";
    }
    if (op == FM_COPY || op == FM_CUT) {
        if (a->folder || !validCluster(&volume, target))
            return "Files only";

        int found = lookupEntry(target, n, &g, &h, 0);
        if (found)
            return found > 0 ? "Name exists" : "Read failed";
        // Make an independent copy first. A failed removal cannot leave
        // two directory entries pointing to the same chain.
        if (!stream(&h, n, &e, 0, 0, 0))
            return "Copy failed";
        if (lookupEntry(target, n, &g, &h, 0) != 1 || g.size != e.size)
            return "Check copy";
        if (op == FM_COPY)
            return 0;
        op = FM_DELETE;
    }

    // Do not synthesize a command string or change the shell working directory.
    if (op == FM_NEW || op == FM_RENAME) {
        if (!validLeafName(name, dest))
            return "Invalid name";
        int found = lookupEntry(dir, dest, &g, &h, 0);
        if (found < 0)
            return "Read failed";
        if (found && (op != FM_RENAME || !sameSlot(&e, &g)))
            return "Name exists";
        int ok = op == FM_NEW ? createDirectory(&h, dest) : renameEntry(&e, &h, n, dest);
        return ok ? 0 : "Write failed";
    }
    if (op != FM_DELETE)
        return "Invalid action";
    if (a->folder && containsCwd(e.cluster))
        return "Folder in use";
    if (removeEntry(&e, a->folder))
        return 0;
    return a->folder ? "Check empty folder" : "Write failed";
}

const char *FatReadText(const char *path, char *out, int *length, int capacity)
{
    Entry e, f;
    U32 dir;
    unsigned char name[256];
    if (!mounted)
        return "No MyOS volume";
    if (*path != '/' || !resolve(path, &dir, name) || lookupEntry(dir, name, &e, &f, 0) != 1 ||
        (e.attr & 16))
        return "File not found";
    if (capacity < 0 || e.size > (U32)capacity || e.size > FILE_LIMIT)
        return "Editor limit: 8 MiB";
    if (!loadStage(&e))
        return "Read failed";
    if (e.size >= 2 && stage[0] == 0x1f && stage[1] == 0x8b)
        return "Gzip file - not plain text";
    if (e.size >= 2 &&
        ((stage[0] == 0xff && stage[1] == 0xfe) || (stage[0] == 0xfe && stage[1] == 0xff)))
        return "UTF-16 - convert to UTF-8";
    if (!Utf8TextValid(stage, e.size))
        return "Not UTF-8 text / binary";
    for (U32 i = 0; i < e.size; i++)
        out[i] = (char)stage[i];
    *length = (int)e.size;
    out[e.size] = 0;
    return 0;
}

// A negative original length means create only. Compare the disk contents
// before replacing a document that Files may have changed while open.
const char *FatWriteText(const char *path, const char *original, int oldN, const char *text, int n)
{
    Entry e, f, g, h;
    U32 dir, old = 0;
    unsigned char name[256];
    if (!mounted || !writeSector)
        return "No MyOS volume";
    if (n < 0 || n > FILE_LIMIT || *path != '/' || !resolve(path, &dir, name))
        return "Check path / name";
    int found = lookupEntry(dir, name, &e, &f, 0);
    if (found < 0)
        return "Read failed";
    if (oldN < 0 && found)
        return "Name exists";
    if (oldN >= 0) {
        if (ftpLocked && found == 1 && ftpSource && e.cluster == ftpSource)
            return "Uploading - use Save As";
        if (!found || (e.attr & 0x19) || e.size != (U32)oldN || !loadStage(&e))
            return "Changed - Save As";
        for (int i = 0; i < oldN; i++)
            if (stage[i] != (unsigned char)original[i])
                return "Changed - Save As";
        old = e.cluster;
    }
    if (!writeNew(found ? &e : &f, name, text, (U32)n, 0))
        return "Write failed";

    if (lookupEntry(dir, name, &g, &h, 0) != 1 || g.size != (U32)n || !loadStage(&g))
        return "Verify failed";
    for (int i = 0; i < n; i++)
        if (stage[i] != (unsigned char)text[i])
            return "Verify failed";
    if (old && !releaseChain(old))
        return "Check disk";
    return 0;
}

int FatPrompt(char path[1024])
{
    if (!mounted) {
        path[0] = 0;
        return 0;
    }
    if (!pathOf(cwd, path, 0)) {
        path[0] = '?';
        path[1] = 0;
        return 0;
    }
    return 1;
}

// 0 absent, 1 existing, -1 no volume, -2 invalid path or read error.
int EditorFileStatus(const char *path)
{
    U32 dir;
    unsigned char n[256];
    Entry e, f;
    if (!mounted)
        return -1;
    if (!resolve(path, &dir, n))
        return -2;
    int result = lookupEntry(dir, n, &e, &f, 0);
    return result < 0 ? -2 : result;
}

int InstallEditorFile(const unsigned char *binary, unsigned size)
{
    unsigned char n[256];
    Entry e, f;
    if (!mounted || !writeSector || !validName("EDITOR.ELF", n) ||
        lookupEntry(2, n, &e, &f, 0) != 0)
        return 0;
    return writeNew(&f, n, (const char *)binary, size, 0) &&
           checkFile("/EDITOR.ELF", (const char *)binary, size, 0);
}

#include "fat32_transfer.inc"
