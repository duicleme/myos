/* Read-only audit: bitmap covers the full FAT32 cluster address space. */
static unsigned char seen[0x2000000];

static int auditChain(U32 c, U32 size, int dir, U32 depth, U32 parent)
{
    U32 steps = 0, start = c;
    int ended = 0;
    if (!dir && !size)
        return c == 0;
    if (depth > 32)
        return 0;
    for (;;) {
        U32 nx;
        int r;
        if (!validCluster(&volume, c) || (seen[c >> 3] & (1u << (c & 7))))
            return 0;
        seen[c >> 3] |= (unsigned char)(1u << (c & 7));
        steps++;
        if (dir && !ended)
            for (U32 i = 0; i < volume.sectorsPerCluster && !ended; i++) {
                // Recursive visits may reuse the shared FAT scratch buffer.
                unsigned char sector[512];
                if (!volume.read(clusterLba(&volume, c) + i, sector))
                    return 0;
                for (U32 j = 0; j < 512; j += 32) {
                    unsigned char *p = sector + j;
                    U32 child = ((readLe16(p + 20) << 16) | readLe16(p + 26)) & 0xfffffff,
                        len = readLe32(p + 28);
                    int sub = p[11] & 16;
                    if (!p[0]) {
                        ended = 1;
                        break;
                    }
                    if (p[0] == 0xe5 || (p[11] & 8))
                        continue;
                    if (p[0] == '.') {
                        if (!sub || (p[1] == '.' ? (child ? child : 2) != parent : child != start))
                            return 0;
                        continue;
                    }
                    if (!auditChain(child, len, sub, depth + 1, start))
                        return 0;
                }
            }
        r = nextCluster(&volume, c, &nx);
        if (r < 0)
            return 0;
        if (!r)
            break;
        c = nx;
    }
    return dir || steps == ((U64)size + volume.sectorsPerCluster * 512 - 1) /
                               (volume.sectorsPerCluster * 512);
}

static int audit(LogLine log, U32 *freeCount)
{
    U32 freeN = 0, hint, count;
    int ok = 1, chains, mirrors = 1, bounds = 1, lost = 1;
    if (!volume.read(volume.base, buf) || !volume.read(volume.base + 6, data))
        return 0;
    for (U32 i = 0; i < 512; i++)
        if (buf[i] != data[i])
            ok = 0;
    if (readLe16(buf + 510) != 0xaa55 || readLe16(buf + 11) != 512 || readLe16(buf + 14) != 32 ||
        buf[16] != 2 || buf[13] != volume.sectorsPerCluster ||
        readLe32(buf + 36) != volume.fatSectors || readLe32(buf + 44) != 2)
        ok = 0;
    log(ok ? "PASS BOOT BPB AND BACKUP" : "FAIL BOOT BPB OR BACKUP");
    for (U32 i = 0; i < (volume.clusters + 9) / 8; i++)
        seen[i] = 0;
    chains = auditChain(2, 0, 1, 0, 2);
    log(chains ? "PASS ROOT CHAINS AND CROSS LINKS" : "FAIL DIRECTORY CHAIN OR CROSS LINK");
    for (U32 i = 0; i < volume.fatSectors; i++) {
        if (!volume.read(volume.fatStart + i, buf) ||
            !volume.read(volume.fatStart + volume.fatSectors + i, data)) {
            log("FAIL FAT IO");
            return 0;
        }
        for (U32 j = 0; j < 128; j++) {
            U32 c = i * 128 + j, n = readLe32(buf + j * 4) & 0xfffffff;
            if (n != (readLe32(data + j * 4) & 0xfffffff))
                mirrors = 0;
            if (!validCluster(&volume, c))
                continue;
            if (!n)
                freeN++;
            else if (n != 0xffffff7 && n < 0xffffff8 && !validCluster(&volume, n))
                bounds = 0;
            if (n && n != 0xffffff7 && !(seen[c >> 3] & (1u << (c & 7))))
                lost = 0;
        }
    }
    log(mirrors ? "PASS FAT TABLE CONSISTENCY" : "FAIL FAT TABLE CONSISTENCY");
    log(bounds ? "PASS CLUSTER BOUNDS" : "FAIL CLUSTER BOUNDS");
    log(chains && lost ? "PASS LOST CLUSTERS" : "FAIL OR UNVERIFIED LOST CLUSTERS");
    if (!volume.read(volume.base + 1, buf) || !volume.read(volume.base + 7, data))
        return 0;
    count = readLe32(buf + 488);
    hint = readLe32(buf + 492);
    int fs = readLe32(buf) == 0x41615252 && readLe32(buf + 484) == 0x61417272 &&
             readLe32(buf + 508) == 0xaa550000 && (count == 0xffffffff || count == freeN) &&
             (hint == 0xffffffff || validCluster(&volume, hint));
    for (U32 i = 0; i < 512; i++)
        if (buf[i] != data[i])
            fs = 0;
    log(fs ? "PASS FSINFO - UNKNOWN COUNTS ALLOWED" : "FAIL FSINFO");
    if (freeCount)
        *freeCount = freeN;
    return ok && chains && mirrors && bounds && lost && fs;
}

// SELFTEST exercises the same mutable command parser used by both shells.
static int commandOK;

static void capture(const char *s)
{
    commandOK = TextEqual(s, "OK");
}

static int runSelfTestCommand(const char *s)
{
    char line[2100];
    U32 i = 0;
    while (s[i] && i < 2099) {
        line[i] = s[i];
        i++;
    }
    line[i] = 0;
    commandOK = 0;
    FatShellCommand(line, capture);
    return commandOK;
}

static int checkFile(const char *path, const char *text, U32 size, int repeat)
{
    U32 dir;
    unsigned char n[256];
    Entry e, f;
    if (!resolve(path, &dir, n) || lookupEntry(dir, n, &e, &f, 0) != 1 || e.size != size ||
        !loadStage(&e))
        return 0;
    for (U32 i = 0; i < size; i++)
        if (stage[i] != (unsigned char)(repeat ? 'A' + i % 26 : text[i]))
            return 0;
    return 1;
}

static void quiet(const char *s)
{
    (void)s;
}

static void selftest(LogLine log)
{
    U32 old = cwd, before = 0, after = 0;
    Entry e, f;
    unsigned char n[256];
    int pass = 0, total = 0;
    if (!audit(quiet, &before)) {
        log("FAIL PRECHECK - RUN CHKDSK");
        return;
    }
    cwd = 2;
    validName("ST160", n);
    if (lookupEntry(2, n, &e, &f, 0) != 0) {
        cwd = old;
        log("FAIL ST160 EXISTS - NO CHANGES");
        return;
    }
#define T(x, label)                                                                                \
    do {                                                                                           \
        total++;                                                                                   \
        if (!(x)) {                                                                                \
            log("FAIL " label);                                                                    \
            goto done;                                                                             \
        }                                                                                          \
        pass++;                                                                                    \
        log("PASS " label);                                                                        \
    } while (0)
    T(runSelfTestCommand("MKDIR /ST160"), "CREATE DIRECTORY");
    T(runSelfTestCommand("CD /ST160"), "ABSOLUTE PATH");
    T(runSelfTestCommand("TOUCH E.TXT") && checkFile("E.TXT", "", 0, 0), "EMPTY FILE");
    T(runSelfTestCommand("WRITE A.TXT HELLO"), "WRITE FILE");
    T(checkFile("A.TXT", "HELLO", 5, 0), "READ AND VERIFY");
    T(runSelfTestCommand("APPEND A.TXT WORLD") && checkFile("A.TXT", "HELLOWORLD", 10, 0),
      "APPEND");
    T(runSelfTestCommand("OVERWRITE A.TXT NEW") && checkFile("A.TXT", "NEW", 3, 0), "OVERWRITE");
    T(runSelfTestCommand("BIG B.TXT"), "MULTI CLUSTER WRITE");
    T(checkFile("B.TXT", "", volume.sectorsPerCluster * 512 + 17, 1), "MULTI CLUSTER READ");
    T(runSelfTestCommand("COPY B.TXT C.TXT") &&
          checkFile("C.TXT", "", volume.sectorsPerCluster * 512 + 17, 1),
      "COPY");
    T(runSelfTestCommand("REN C.TXT D.TXT"), "RENAME");
    T(runSelfTestCommand("MKDIR SUB"), "SUBDIRECTORY");
    T(runSelfTestCommand("MOVE D.TXT SUB/"), "MOVE");
    T(runSelfTestCommand("CD SUB") && checkFile("../A.TXT", "NEW", 3, 0) &&
          checkFile("D.TXT", "", volume.sectorsPerCluster * 512 + 17, 1),
      "RELATIVE PATH");
    T(runSelfTestCommand("DEL D.TXT") && runSelfTestCommand("CD ..") &&
          runSelfTestCommand("RMDIR SUB"),
      "REMOVE SUBDIRECTORY");
    T(runSelfTestCommand("DEL A.TXT") && runSelfTestCommand("DEL B.TXT") &&
          runSelfTestCommand("DEL E.TXT"),
      "DELETE FILES");
    T(runSelfTestCommand("CD /") && runSelfTestCommand("RMDIR ST160"), "REMOVE TEST DIRECTORY");
    T(audit(quiet, &after), "FINAL INTEGRITY");
    T(after == before, "FREE CLUSTER RECOVERY");
done:
    cwd = old;
    LogHex(log, "TOTAL HEX ", total);
    LogHex(log, "PASSED HEX ", pass);
    log(pass == total ? "ALL TESTS PASSED" : "FAIL SELFTEST - ST160 MAY REMAIN");
#undef T
}
