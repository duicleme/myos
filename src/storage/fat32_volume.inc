// Boot-time probing, explicit formatting and read/write verification.
/* Read every byte of a file, with a bounded chain and FNV-1a checksum. */
static int readFile(Volume *v, U32 c, U32 size, LogLine log)
{
    U32 left = size, hash = 2166136261u, steps = 0, preview = 0;
    char line[48];
    if (!size) {
        if (c)
            return 0;
        log("OK EMPTY FILE");
        return 1;
    }
    while (left) {
        if (!validCluster(v, c) || ++steps > v->clusters)
            return 0;
        for (U32 i = 0; i < v->sectorsPerCluster && left; i++) {
            U32 n = left < v->sectorSize ? left : v->sectorSize;
            if (!v->read(clusterLba(v, c) + i, data))
                return 0;
            for (U32 j = 0; j < n; j++) {
                hash = (hash ^ data[j]) * 16777619u;
                if (preview < 32) {
                    unsigned char ch = data[j];
                    line[preview++] = (ch >= 32 && ch < 127) ? (char)ch : '.';
                }
            }
            left -= n;
        }
        {
            int r = nextCluster(v, c, &c);
            if (left ? r != 1 : r != 0)
                return 0;
        }
    }
    line[preview] = 0;
    log("FILE PREVIEW (ASCII)");
    log(line);
    {
        char msg[] = "OK FILE FNV1A 00000000";
        for (U32 i = 0; i < 8; i++)
            msg[14 + i] = "0123456789ABCDEF"[(hash >> (28 - 4 * i)) & 15];
        log(msg);
    }
    return 1;
}

static int mount(FatRead read, U32 s, U64 base, U64 len, LogLine log)
{
    Volume v;
    U32 res, nf, total, root, flags, active = 0, shown = 0, steps = 0, file = 0;
    U32 fc = 0, fs = 0;
    int found = 0;
    if (!len || !read(base, buf))
        return 0;
    if (readLe16(buf + 510) != 0xaa55 || readLe16(buf + 11) != s || readLe16(buf + 17) ||
        readLe16(buf + 22) || readLe16(buf + 19) || readLe16(buf + 42))
        return 0;
    v.read = read;
    v.sectorSize = s;
    v.base = base;
    v.sectorsPerCluster = buf[13];
    res = readLe16(buf + 14);
    nf = buf[16];
    v.fatSectors = readLe32(buf + 36);
    total = readLe32(buf + 32);
    root = readLe32(buf + 44);
    flags = readLe16(buf + 40);
    if (!v.sectorsPerCluster || v.sectorsPerCluster > 128 ||
        (v.sectorsPerCluster & (v.sectorsPerCluster - 1)) || !res || !nf || nf > 2 ||
        !v.fatSectors || total > len)
        return 0;
    if (flags & 128)
        active = flags & 15;
    if (active >= nf)
        return 0;
    v.first = (U64)res + (U64)nf * v.fatSectors;
    v.fatStart = base + res + (U64)active * v.fatSectors;
    if (v.first >= total)
        return 0;
    v.clusters = (U32)((total - v.first) / v.sectorsPerCluster);
    if (v.clusters < 65525 || v.clusters > 0x0fffffeeu ||
        (U64)v.fatSectors * s / 4 < (U64)v.clusters + 2 || !validCluster(&v, root))
        return 0;
    log("OK FAT32 BPB VALID");
    log("OK FAT32 READ ONLY MOUNT");
    while (!found) {
        if (!validCluster(&v, root) || ++steps > v.clusters) {
            log("FAIL ROOT CHAIN");
            return 0;
        }
        for (U32 i = 0; i < v.sectorsPerCluster && !found; i++) {
            if (!read(clusterLba(&v, root) + i, buf)) {
                log("FAIL ROOT READ");
                return 0;
            }
            for (U32 j = 0; j < s; j += 32) {
                unsigned char *e = buf + j;
                char name[32];
                U32 n = 0;
                if (!e[0]) {
                    found = 1;
                    break;
                }
                if (e[0] == 0xe5 || (e[11] & 8))
                    continue;
                name[n++] = (e[11] & 16) ? 'D' : 'F';
                name[n++] = ' ';
                for (U32 k = 0; k < 8 && e[k] != ' '; k++)
                    name[n++] = (e[k] >= 32 && e[k] < 127) ? (char)e[k] : '?';
                if (e[8] != ' ') {
                    name[n++] = '.';
                    for (U32 k = 8; k < 11 && e[k] != ' '; k++)
                        name[n++] = (e[k] >= 32 && e[k] < 127) ? (char)e[k] : '?';
                }
                name[n] = 0;
                if (shown < 8) {
                    log(name);
                    shown++;
                }
                if (!(e[11] & 16) && e[0] == 'T' && e[1] == 'E' && e[2] == 'S' && e[3] == 'T' &&
                    e[4] == ' ' && e[5] == ' ' && e[6] == ' ' && e[7] == ' ' && e[8] == 'T' &&
                    e[9] == 'X' && e[10] == 'T') {
                    fc = ((readLe16(e + 20) << 16) | readLe16(e + 26)) & 0x0fffffffu;
                    fs = readLe32(e + 28);
                    file = 1;
                }
            }
        }
        if (!found) {
            int r = nextCluster(&v, root, &root);
            if (r < 0) {
                log("FAIL ROOT CHAIN");
                return 0;
            }
            if (!r)
                break;
        }
    }
    log("OK ROOT DIRECTORY READ");
    if (!file) {
        log("TEST.TXT NOT FOUND - READ SKIPPED");
        return 1;
    }
    if (fs > 1048576u) {
        log("TEST.TXT TOO LARGE - READ SKIPPED");
        return 1;
    }
    log("READ TEST.TXT");
    if (!readFile(&v, fc, fs, log)) {
        log("FAIL FILE READ OR CHAIN");
        return 0;
    }
    return 1;
}

int Fat32Probe(FatRead read, U32 s, U64 count, LogLine log)
{
    U64 starts[4], sizes[4];
    U32 protective = 0;
    log("14 FAT32 DRIVER 1.3.0 MOUNT");
    if (s < 512 || s > 4096 || (s & (s - 1)) || !count || !read(0, buf))
        return 0;
    if (mount(read, s, 0, count, log))
        return 1;
    if (!read(0, buf) || readLe16(buf + 510) != 0xaa55)
        goto missing;
    for (U32 i = 0; i < 4; i++) {
        unsigned char *p = buf + 446 + 16 * i;
        starts[i] = readLe32(p + 8);
        sizes[i] = readLe32(p + 12);
        if (p[4] == 0xee)
            protective = 1;
        if (p[4] != 0x0b && p[4] != 0x0c && p[4] != 0x1b && p[4] != 0x1c)
            sizes[i] = 0;
    }
    if (protective) {
        U64 table;
        U32 entries, es;
        if (count < 2 || !read(1, buf) || readLe64(buf) != 0x5452415020494645ULL)
            goto missing;
        table = readLe64(buf + 72);
        entries = readLe32(buf + 80);
        es = readLe32(buf + 84);
        if (es != 128 || !table || table >= count || !entries || entries > 4096)
            goto missing;
        for (U32 i = 0; i < entries; i++) {
            U64 sec = table + ((U64)i * es) / s;
            U32 off = (i * es) % s;
            U64 a, b;
            if (sec >= count || !read(sec, buf))
                break;
            if (!readLe64(buf + off) && !readLe64(buf + off + 8))
                continue;
            a = readLe64(buf + off + 32);
            b = readLe64(buf + off + 40);
            if (a && a <= b && b < count && mount(read, s, a, b - a + 1, log))
                return 1;
        }
    } else
        for (U32 i = 0; i < 4; i++)
            if (starts[i] && starts[i] < count && sizes[i] && sizes[i] <= count - starts[i] &&
                mount(read, s, starts[i], sizes[i], log))
                return 1;
missing:
    log("FAT32 NOT FOUND OR UNSUPPORTED");
    return 0;
}

/* Explicitly authorized, dedicated disposable namespace only. Old partition metadata
   is overwritten. A standard MBR and FAT32 volume are created. */
static void writeLe16(unsigned char *p, U32 n)
{
    p[0] = (unsigned char)n;
    p[1] = (unsigned char)(n >> 8);
}

static void writeLe32(unsigned char *p, U32 n)
{
    writeLe16(p, n);
    writeLe16(p + 2, n >> 16);
}

static void clearSector(U32 s)
{
    for (U32 i = 0; i < s; i++)
        buf[i] = 0;
}

static int verifiedWrite(FatRead read, FatWrite write, U64 l, U32 s)
{
    if (!write(l, buf) || !read(l, data))
        return 0;
    for (U32 i = 0; i < s; i++)
        if (buf[i] != data[i])
            return 0;
    return 1;
}

int Fat32FormatDisk(FatRead read, FatWrite write, U32 s, U64 count, LogLine log)
{
    const U32 base = 2048, res = 32;
    U32 total, fat, clusters, sectorsPerCluster = 1;
    if (s != 512 || count <= base + 70000ULL || count > 0xffffffffULL) {
        log("FORMAT REFUSED: SIZE OR SECTOR");
        return 0;
    }
    total = (U32)(count - base - 34);
    if (total > 67108864u)
        sectorsPerCluster = 64;
    else if (total > 16777216u)
        sectorsPerCluster = 32;
    else if (total > 2097152u)
        sectorsPerCluster = 8;
    fat = (U32)(((U64)total / sectorsPerCluster + 2 + 127) / 128);
    if ((U64)res + 2ULL * fat >= total)
        return 0;
    clusters = (total - res - 2 * fat) / sectorsPerCluster;
    if (clusters < 65525 || clusters > 0x0fffffeeu)
        return 0;
    /* Remove old primary/backup GPT and MBR metadata before creating MBR. */
    log("REMOVING OLD PARTITION METADATA");
    clearSector(s);
    for (U32 i = 0; i < 34; i++) {
        if (!verifiedWrite(read, write, i, s) || !verifiedWrite(read, write, count - 1 - i, s))
            goto fail;
    }
    /* Initialize reserved area, both FAT copies and root cluster. */
    log("INITIALIZING RESERVED SECTORS");
    clearSector(s);
    for (U32 i = 0; i < res; i++)
        if (!verifiedWrite(read, write, base + i, s))
            goto fail;
    for (U32 copy = 0; copy < 2; copy++) {
        log(copy ? "INITIALIZING FAT TABLE 2" : "INITIALIZING FAT TABLE 1");
        for (U32 i = 0; i < fat; i++) {
            clearSector(s);
            if (!i) {
                writeLe32(buf, 0x0ffffff8);
                writeLe32(buf + 4, 0x0fffffff);
                writeLe32(buf + 8, 0x0fffffff);
            }
            if (!verifiedWrite(read, write, base + res + (U64)copy * fat + i, s))
                goto fail;
        }
    }
    log("INITIALIZING ROOT DIRECTORY");
    clearSector(s);
    for (U32 i = 0; i < sectorsPerCluster; i++)
        if (!verifiedWrite(read, write, base + res + 2ULL * fat + i, s))
            goto fail;
    clearSector(s);
    writeLe32(buf, 0x41615252);
    writeLe32(buf + 484, 0x61417272);
    writeLe32(buf + 488, clusters - 1);
    writeLe32(buf + 492, 3);
    writeLe32(buf + 508, 0xaa550000);
    if (!verifiedWrite(read, write, base + 1, s) || !verifiedWrite(read, write, base + 7, s))
        goto fail;
    clearSector(s);
    buf[0] = 0xeb;
    buf[1] = 0x58;
    buf[2] = 0x90;
    {
        const char *o = "MSWIN4.1";
        for (U32 i = 0; i < 8; i++)
            buf[3 + i] = o[i];
    }
    writeLe16(buf + 11, s);
    buf[13] = (unsigned char)sectorsPerCluster;
    writeLe16(buf + 14, res);
    buf[16] = 2;
    buf[21] = 0xf8;
    writeLe16(buf + 24, 63);
    writeLe16(buf + 26, 255);
    writeLe32(buf + 28, base);
    writeLe32(buf + 32, total);
    writeLe32(buf + 36, fat);
    writeLe32(buf + 44, 2);
    writeLe16(buf + 48, 1);
    writeLe16(buf + 50, 6);
    buf[64] = 0x80;
    buf[66] = 0x29;
    writeLe32(buf + 67, 0x12341200);
    {
        const char *label = "NO NAME    FAT32   ";
        for (U32 i = 0; i < 19; i++)
            buf[71 + i] = label[i];
    }
    writeLe16(buf + 510, 0xaa55);
    if (!verifiedWrite(read, write, base + 6, s) || !verifiedWrite(read, write, base, s))
        goto fail;
    /* Publish partition only after all filesystem metadata is verified. */
    clearSector(s);
    buf[447] = 0xfe;
    buf[448] = 0xff;
    buf[449] = 0xff;
    buf[450] = 0x0c;
    buf[451] = 0xfe;
    buf[452] = 0xff;
    buf[453] = 0xff;
    writeLe32(buf + 454, base);
    writeLe32(buf + 458, total);
    writeLe16(buf + 510, 0xaa55);
    if (!verifiedWrite(read, write, 0, s))
        goto fail;
    log("OK FAT32 FORMAT AND READBACK");
    return 1;
fail:
    log("FAIL FORMAT IO - PARTIAL INITIALIZATION POSSIBLE");
    return 0;
}

/* Write test limited to the MBR volume produced by our formatter. */
static int writeTest(FatRead read, FatWrite write, U32 s, U64 count, LogLine log, int reopen)
{
    const char name[] = "TEST    TXT", payload[] = "HELLO WORLD!";
    U32 base, total, fat, sectorsPerCluster, res, clusters, root, slot = 0, chosen = 0, fc = 0,
                                                                  fs = 0;
    U64 fatStart, first, dir = 0;
    int exists = 0, haveSlot = 0, ended = 0;
    if (!reopen)
        log("14 FAT32 DRIVER 1.3.0 RW TEST");
    if (s != 512 || !read(0, buf) || readLe16(buf + 510) != 0xaa55 || buf[450] != 0x0c)
        goto fail;
    base = readLe32(buf + 454);
    total = readLe32(buf + 458);
    if (base != 2048 || !total || (U64)base + total > count || !read(base, buf))
        goto fail;
    res = readLe16(buf + 14);
    fat = readLe32(buf + 36);
    sectorsPerCluster = buf[13];
    root = readLe32(buf + 44);
    if (readLe16(buf + 510) != 0xaa55 || readLe16(buf + 11) != s || res != 32 || buf[16] != 2 ||
        root != 2 || readLe16(buf + 40) || readLe16(buf + 42) || readLe16(buf + 17) ||
        readLe16(buf + 22) || readLe16(buf + 19) || readLe32(buf + 32) != total ||
        readLe32(buf + 67) != 0x12341200 || readLe16(buf + 48) != 1 || readLe16(buf + 50) != 6 ||
        !fat || !sectorsPerCluster || sectorsPerCluster > 128 ||
        (sectorsPerCluster & (sectorsPerCluster - 1)))
        goto fail;
    if ((U64)res + 2ULL * fat >= total)
        goto fail;
    clusters = (total - res - 2 * fat) / sectorsPerCluster;
    if (clusters < 65525 || clusters > 0x0fffffee || (U64)fat * s / 4 < clusters + 2ULL)
        goto fail;
    fatStart = (U64)base + res;
    first = fatStart + 2ULL * fat;
    if (!read(fatStart, buf) || !read(fatStart + fat, data) ||
        (readLe32(buf + 8) & 0xfffffff) < 0xffffff8 || (readLe32(data + 8) & 0xfffffff) < 0xffffff8)
        goto fail;
    log("OK FAT32 BPB VALID");
    log("OK FAT32 READ WRITE MOUNT");
    for (U32 i = 0; i < sectorsPerCluster && !ended; i++) {
        if (!read(first + i, buf))
            goto fail;
        for (U32 j = 0; j < s; j += 32) {
            unsigned char *e = buf + j;
            U32 k = 0;
            if (!e[0] || e[0] == 0xe5) {
                if (!haveSlot) {
                    dir = first + i;
                    slot = j;
                    haveSlot = 1;
                }
                if (!e[0]) {
                    ended = 1;
                    break;
                }
                continue;
            }
            while (k < 11 && e[k] == (unsigned char)name[k])
                k++;
            if (k == 11) {
                if (exists || (e[11] & 0x18))
                    goto fail;
                exists = 1;
                fc = ((readLe16(e + 20) << 16) | readLe16(e + 26)) & 0xfffffff;
                fs = readLe32(e + 28);
            }
        }
    }
    if (!exists) {
        if (reopen || !haveSlot)
            goto fail;
        for (U32 i = 0; i < fat && !chosen; i++) {
            if (!read(fatStart + i, buf) || !read(fatStart + fat + i, data))
                goto fail;
            for (U32 j = 0; j < s; j += 4) {
                U64 c = (U64)i * (s / 4) + j / 4;
                if (c >= 3 && c < clusters + 2ULL && !(readLe32(buf + j) & 0xfffffff) &&
                    !(readLe32(data + j) & 0xfffffff)) {
                    chosen = (U32)c;
                    break;
                }
            }
        }
        if (!chosen)
            goto fail;
        log("OK FREE CLUSTER FOUND");
        for (U32 i = 0; i < sectorsPerCluster; i++) {
            clearSector(s);
            if (!i)
                for (U32 j = 0; j < sizeof(payload) - 1; j++)
                    buf[j] = (unsigned char)payload[j];
            if (!verifiedWrite(read, write, first + (U64)(chosen - 2) * sectorsPerCluster + i, s))
                goto fail;
        }
        log("OK WRITE FILE DATA");
        for (U32 copy = 0; copy < 2; copy++) {
            U64 l = fatStart + (U64)copy * fat + chosen / (s / 4);
            U32 off = (chosen % (s / 4)) * 4;
            if (!read(l, buf) || (readLe32(buf + off) & 0xfffffff))
                goto fail;
            writeLe32(buf + off, (readLe32(buf + off) & 0xf0000000) | 0xfffffff);
            if (!verifiedWrite(read, write, l, s))
                goto fail;
        }
        log("OK ALLOCATE CLUSTER / BOTH FATS");
        for (U32 i = 0; i < 2; i++) {
            U64 l = (U64)base + (i ? 7 : 1);
            if (!read(l, buf) || readLe32(buf) != 0x41615252 || readLe32(buf + 484) != 0x61417272 ||
                readLe32(buf + 508) != 0xaa550000)
                goto fail;
            writeLe32(buf + 488, 0xffffffff);
            writeLe32(buf + 492, 0xffffffff);
            if (!verifiedWrite(read, write, l, s))
                goto fail;
        }
        if (!read(dir, buf) || (buf[slot] && buf[slot] != 0xe5))
            goto fail;
        for (U32 j = 0; j < 32; j++)
            buf[slot + j] = 0;
        for (U32 j = 0; j < 11; j++)
            buf[slot + j] = (unsigned char)name[j];
        buf[slot + 11] = 0x20;
        writeLe16(buf + slot + 16, 0x21);
        writeLe16(buf + slot + 18, 0x21);
        writeLe16(buf + slot + 24, 0x21);
        writeLe16(buf + slot + 20, chosen >> 16);
        writeLe16(buf + slot + 26, chosen);
        writeLe32(buf + slot + 28, sizeof(payload) - 1);
        if (!verifiedWrite(read, write, dir, s))
            goto fail;
        log("OK CREATE TEST.TXT");
        /* Reopen from disk, not from cached metadata. */
        return writeTest(read, write, s, count, log, 1);
    }
    log("OK EXISTING TEST.TXT FOUND");
    if (fs != sizeof(payload) - 1 || fc < 3 || fc - 2 >= clusters)
        goto fail;
    for (U32 i = 0; i < 2; i++) {
        if (!read(fatStart + (U64)i * fat + fc / (s / 4), buf) ||
            (readLe32(buf + (fc % (s / 4)) * 4) & 0xfffffff) < 0xffffff8)
            goto fail;
    }
    if (!read(first + (U64)(fc - 2) * sectorsPerCluster, buf))
        goto fail;
    log("OK READ TEST.TXT");
    for (U32 i = 0; i < sizeof(payload) - 1; i++)
        if (buf[i] != (unsigned char)payload[i])
            goto fail;
    log("OK DATA VERIFY");
    log(payload);
    return 1;
fail:
    log("FAIL RW TEST - NO FORMAT");
    return 0;
}

int Fat32WriteTest(FatRead read, FatWrite write, U32 s, U64 count, LogLine log)
{
    return writeTest(read, write, s, count, log, 0);
}
