// Shell-only parsing. Files uses the same operations directly through FatManage.
static void fileHelp(LogLine log)
{
    log("DIR TYPE WRITE BIG REN DEL");
    log("MKDIR RMDIR CD FREE CLS EXIT");
    log("WRITE NAME.TXT TEXT / BIG NAME [BYTES/K/M/G]");
    log("COPY MOVE APPEND TOUCH TREE PWD VOL");
    log("WRITE NEW ONLY / OVERWRITE NAME TEXT");
    log("PATHS: /DIR/FILE OR ../FILE");
    log("COPY MOVE SOURCE DEST OR DIRECTORY");
    log("USE DOUBLE QUOTES FOR SPACES");
    log("SELFTEST CHKDSK");
}

static int printFreeClusters(LogLine log)
{
    U32 total = 0;
    for (U32 i = 0; i < volume.fatSectors; i++) {
        if (!volume.read(volume.fatStart + i, sectorBuffer))
            return 0;
        for (U32 j = 0; j < 128; j++) {
            if (validCluster(&volume, i * 128 + j) && !(readLe32(sectorBuffer + j * 4) & 0xfffffff))
                total++;
        }
    }
    char msg[] = "FREE CLUSTERS 00000000";
    for (U32 i = 0; i < 8; i++)
        msg[14 + i] = "0123456789ABCDEF"[(total >> (28 - i * 4)) & 15];
    log(msg);
    return 1;
}

static int createFileCommand(const char *cmd, Entry *slot, const unsigned char *name, char *args)
{
    if (TextEqual(cmd, "TOUCH"))
        return writeNew(slot, name, "", 0, 0);
    if (TextEqual(cmd, "WRITE"))
        return writeNew(slot, name, args, TextLength(args), 0);
    if (TextEqual(cmd, "MKDIR"))
        return createDirectory(slot, name);
    if (TextEqual(cmd, "BIG")) {
        U32 bytes;
        if (!bigSize(nextArgument(&args), &bytes) || *nextArgument(&args))
            return 0;
        return writeNew(slot, name, "", bytes, 1);
    }
    return 0;
}

static int existingFileCommand(const char *cmd, Entry *entry, const unsigned char *name, char *args,
                               LogLine log)
{
    if (TextEqual(cmd, "TYPE"))
        return !(entry->attr & ATTR_DIRECTORY) && showFile(entry, log);
    if (entry->attr & (ATTR_READ_ONLY | ATTR_VOLUME))
        return 0;
    if (TextEqual(cmd, "REN")) {
        unsigned char dest[256];
        Entry found, slot;
        if (!validLeafName(nextArgument(&args), dest))
            return 0;
        int exists = lookupEntry(entry->parentDir, dest, &found, &slot, 0);
        if (exists < 0 || (exists && !sameSlot(entry, &found)))
            return 0;
        return renameEntry(entry, &slot, name, dest);
    }
    if (TextEqual(cmd, "DEL") || TextEqual(cmd, "RMDIR"))
        return removeEntry(entry, TextEqual(cmd, "RMDIR"));
    if (entry->attr & ATTR_DIRECTORY)
        return 0;
    if (TextEqual(cmd, "COPY") || TextEqual(cmd, "MOVE")) {
        U32 parent;
        unsigned char dest[256];
        Entry found, slot;
        if (!destination(nextArgument(&args), &parent, dest, name) ||
            lookupEntry(parent, dest, &found, &slot, 0) != 0)
            return 0;
        return TextEqual(cmd, "COPY") ? stream(&slot, dest, entry, 0, 0, 0)
                                      : relocate(entry, &slot, dest);
    }
    if (TextEqual(cmd, "APPEND") || TextEqual(cmd, "OVERWRITE")) {
        const Entry *prefix = TextEqual(cmd, "APPEND") ? entry : 0;
        // stream publishes the new chain before we release the old one.
        return stream(entry, name, prefix, args, TextLength(args), 0) &&
               releaseChain(entry->cluster);
    }
    return 0;
}

static int pathCommand(const char *cmd, char *line, LogLine log)
{
    char *path = nextArgument(&line);
    U32 parent;
    if (TextEqual(cmd, "CD")) {
        if (!directoryPath(path, &parent))
            return 0;
        cwd = parent;
        return 1;
    }
    unsigned char name[256];
    Entry entry, slot;
    if (!resolve(path, &parent, name))
        return 0;
    int found = lookupEntry(parent, name, &entry, &slot, 0);
    if (found < 0)
        return 0;
    return found ? existingFileCommand(cmd, &entry, name, line, log)
                 : createFileCommand(cmd, &slot, name, line);
}

void FatShellCommand(char *line, LogLine log)
{
    const char *cmd = nextArgument(&line);
    U32 parent;
    const char *failed = "FAIL COMMAND OR IO - CHECK NAME / VOLUME";
    if (TextEqual(cmd, "HELP")) {
        fileHelp(log);
        return;
    }
    if (!mounted) {
        log("FAIL NO MOUNTED VOLUME");
        return;
    }
    if (TextEqual(cmd, "SELFTEST"))
        selftest(log);
    else if (TextEqual(cmd, "CHKDSK"))
        log(audit(log, 0) ? "FILE SYSTEM IS HEALTHY" : "FAIL INTEGRITY CHECK");
    else if (TextEqual(cmd, "PWD")) {
        static char path[1024];
        log(pathOf(cwd, path, 0) ? path : "FAIL PATH");
    } else if (TextEqual(cmd, "TREE")) {
        if (!directoryPath(nextArgument(&line), &parent) || !tree(parent, 0, log))
            log("FAIL TREE OR DEPTH LIMIT");
    } else if (TextEqual(cmd, "VOL")) {
        LogHex(log, "VOLUME BASE HEX ", volume.base);
        LogHex(log, "CLUSTER BYTES HEX ", volume.sectorsPerCluster * 512);
        LogHex(log, "DATA BYTES HEX ", (U64)volume.clusters * volume.sectorsPerCluster * 512);
    } else if (TextEqual(cmd, "DIR")) {
        Entry entry, slot;
        if (!directoryPath(nextArgument(&line), &parent) ||
            lookupEntry(parent, 0, &entry, &slot, log) < 0)
            log("FAIL DIR");
    } else if (TextEqual(cmd, "FREE")) {
        if (!printFreeClusters(log))
            log(failed);
    } else
        log(pathCommand(cmd, line, log) ? "OK" : failed);
}
