// Sequential network and media I/O. No per-file allocation.
// Download writer: one independent sector buffer; no whole-file staging.
static struct {
    Entry entry;
    unsigned char name[256], sector[512];
    U32 first, last, index, used, size;
    int active;
} download;

const char *FatDownloadBegin(const char *path)
{
    U32 dir;
    Entry existing;
    if (download.active)
        return "Download already open";
    if (!mounted || !writeSector)
        return "No MyOS volume";
    if (!resolve(path, &dir, download.name))
        return "Invalid download path";
    int r = lookupEntry(dir, download.name, &existing, &download.entry, 0);
    if (r < 0)
        return "Directory read failed";
    if (r)
        return "Name exists - choose a new file";
    download.first = download.last = download.index = download.used = download.size = 0;
    download.active = 1;
    return 0;
}

static int downloadSector(void)
{
    if (!download.last || download.index == volume.sectorsPerCluster) {
        U32 c;
        if (!allocateCluster(&c, 0))
            return 0;
        if (download.last && !writeFatEntry(download.last, c)) {
            releaseChain(c);
            return 0;
        }
        if (!download.first)
            download.first = c;
        download.last = c;
        download.index = 0;
    }
    for (U32 k = download.used; k < 512; k++)
        download.sector[k] = 0;
    U64 l = clusterLba(&volume, download.last) + download.index;
    if (!writeSector(l, download.sector) || !volume.read(l, sectorBuffer))
        return 0;
    for (U32 k = 0; k < 512; k++)
        if (sectorBuffer[k] != download.sector[k])
            return 0;
    download.index++;
    download.used = 0;
    return 1;
}

int FatDownloadWrite(const unsigned char *bytes, unsigned count)
{
    if (!download.active || count > 0xffffffffu - download.size ||
        (U64)download.size + count > (U64)volume.clusters * volume.sectorsPerCluster * 512)
        return 0;
    while (count) {
        U32 n = 512 - download.used;
        if (n > count)
            n = count;
        for (U32 k = 0; k < n; k++)
            download.sector[download.used + k] = bytes[k];
        download.used += n;
        download.size += n;
        bytes += n;
        count -= n;
        if (download.used == 512 && !downloadSector())
            return 0;
    }
    return 1;
}

int FatDownloadAbort(void)
{
    if (!download.active)
        return 1;
    download.active = 0;
    return releaseChain(download.first);
}

int FatDownloadFinish(void)
{
    if (!download.active)
        return 0;
    if (download.used && !downloadSector())
        return 0;
    // Check for a collision again immediately before publishing.
    Entry e, f;
    int r = lookupEntry(download.entry.parentDir, download.name, &e, &f, 0);
    if (r != 0)
        return 0;
    if (!publish(&f, download.name, download.first, download.size, 32)) {
        // After ambiguous directory I/O, only free a confirmed unpublished chain.
        // If the entry was written successfully, it is safe to report completion.
        int check = lookupEntry(download.entry.parentDir, download.name, &e, &f, 0);
        if (check == 0)
            return 0; // caller aborts and releases the chain
        download.active = 0;
        return check == 1 && e.cluster == download.first && e.size == download.size &&
               !(e.attr & 16);
    }
    download.active = 0;
    return 1;
}

typedef struct {
    U32 cluster, index, offset, left, steps;
    int active, loaded;
    unsigned char sector[512];
} Reader;

static Reader readers[2];
static int ftpReader;
#define upload readers[ftpReader]

void FatFtpContext(int enter)
{
    ftpReader = !!enter;
}

int FatDirectory(const char *path, unsigned *cluster)
{
    return mounted && directoryPath(path, cluster);
}

static FatRun bulkRead;
static FatRead bulkOwner;

void FatSetBulk(FatRead owner, FatRun run)
{
    bulkOwner = owner;
    bulkRead = run;
}

int FatUploadBegin(const char *path, unsigned *size)
{
    U32 dir;
    unsigned char name[256];
    Entry e, f;
    if (upload.active || !mounted || !resolve(path, &dir, name) ||
        lookupEntry(dir, name, &e, &f, 0) != 1 || (e.attr & 0x18) || (!e.size && e.cluster) ||
        (e.size && !validCluster(&volume, e.cluster)))
        return 0;
    if (ftpReader)
        ftpSource = e.cluster;
    upload.cluster = e.cluster;
    upload.left = e.size;
    upload.index = upload.offset = upload.steps = 0;
    upload.active = 1;
    upload.loaded = 0;
    *size = e.size;
    return 1;
}

int FatUploadRead(unsigned char *bytes, unsigned capacity)
{
    unsigned done = 0;
    if (!upload.active)
        return -1;
    while (upload.left && done < capacity) {
        if (!upload.loaded) {
            if (upload.index == volume.sectorsPerCluster) {
                U32 c;
                if (++upload.steps >= volume.clusters ||
                    nextCluster(&volume, upload.cluster, &c) != 1)
                    return -1;
                upload.cluster = c;
                upload.index = 0;
            }
            if (bulkRead && volume.read == bulkOwner && !upload.offset && capacity - done >= 1024 &&
                upload.left >= 1024) {
                U32 count = volume.sectorsPerCluster - upload.index;
                if (count > 8)
                    count = 8;
                if (count > (capacity - done) / 512)
                    count = (capacity - done) / 512;
                if (count > upload.left / 512)
                    count = upload.left / 512;
                if (count > 1) {
                    if (!bulkRead(clusterLba(&volume, upload.cluster) + upload.index, bytes + done,
                                  count))
                        return -1;
                    done += count * 512;
                    upload.left -= count * 512;
                    upload.index += count;
                    if (!upload.left) {
                        U32 c;
                        if (nextCluster(&volume, upload.cluster, &c) != 0)
                            return -1;
                    }
                    continue;
                }
            }
            if (!volume.read(clusterLba(&volume, upload.cluster) + upload.index, upload.sector))
                return -1;
            upload.loaded = 1;
        }
        unsigned n = 512 - upload.offset;
        if (n > capacity - done)
            n = capacity - done;
        if (n > upload.left)
            n = upload.left;
        for (unsigned i = 0; i < n; i++)
            bytes[done + i] = upload.sector[upload.offset + i];
        upload.offset += n;
        upload.left -= n;
        done += n;
        if (upload.offset == 512) {
            upload.offset = 0;
            upload.index++;
            upload.loaded = 0;
        }
        if (!upload.left) {
            U32 c;
            if (nextCluster(&volume, upload.cluster, &c) != 0)
                return -1;
        }
    }
    return (int)done;
}

void FatUploadClose(void)
{
    upload.active = 0;
}

unsigned FatUploadClusterBytes(void)
{
    return mounted && upload.active ? volume.sectorsPerCluster * 512u : 0;
}

int FatUploadIndex(unsigned *map, unsigned count)
{
    U32 step = FatUploadClusterBytes(), c = upload.cluster;
    if (!map || !step || !upload.left || count != 1 + (upload.left - 1) / step ||
        count > volume.clusters) return 0;
    for (U32 i = 0; i < count; i++) {
        U32 next;
        if (!validCluster(&volume, c) ||
            nextCluster(&volume, c, &next) != (i + 1 < count ? 1 : 0)) return 0;
        map[i] = c;
        if (i + 1 < count) c = next;
    }
    return 1;
}

/* Read aligned blocks into a cache with room for the final partial sector. */
int FatUploadBlock(const unsigned *map, unsigned offset, unsigned char *out, unsigned bytes)
{
    U32 step = FatUploadClusterBytes();
    if (!step || !map || !out || offset % 512 || offset > upload.left ||
        bytes > upload.left - offset) return 0;
    while (bytes) {
        U32 c = map[offset / step], sector = offset % step / 512;
        U32 run = volume.sectorsPerCluster - sector;
        if (run > 8) run = 8;
        if (run > 1 + (bytes - 1) / 512) run = 1 + (bytes - 1) / 512;
        if (!validCluster(&volume, c)) return 0;
        if (run > 1 && bulkRead && volume.read == bulkOwner) {
            if (!bulkRead(clusterLba(&volume, c) + sector, out, run)) return 0;
        } else {
            run = 1;
            if (!volume.read(clusterLba(&volume, c) + sector, out)) return 0;
        }
        if (bytes <= run * 512) break;
        bytes -= run * 512;
        offset += run * 512;
        out += run * 512;
    }
    return 1;
}
