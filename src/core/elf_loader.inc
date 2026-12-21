// Initialize exactly the table and application RAM allocation used by Load.
static void SetupRoot(U64 *root, const U64 *src)
{
    for (unsigned j = 0; j < 512; j++)
        root[j] = src[j] & ~4ULL;
    for (unsigned j = 512; j < (PAGES + TABLE_PAGES) * 512; j++)
        root[j] = 0;
    root[257] = (U64)(root + 512) | 7;
    root[512] = (U64)(root + 1024) | 7;
    for (unsigned j = 0; j < PT_COUNT; j++)
        root[1024 + j] = (U64)(root + 1536 + j * 512) | 7;
}

#pragma pack(push, 1)

typedef struct {
    Byte id[16];
    unsigned short type, machine;
    unsigned version;
    U64 entry, phoff, shoff;
    unsigned flags;
    unsigned short eh, pe, pn, se, sn, si;
} Header;

typedef struct {
    unsigned type, flags;
    U64 off, va, pa, file, mem, align;
} Segment;

#pragma pack(pop)

static const char *Load(const Byte *file, U64 size, U64 *root, U64 *ip, U64 nx)
{
    const Header *h = (const Header *)file;
    U64 *pt = root + 1536;
    Byte *ram = (Byte *)(root + TABLE_PAGES * 512);
    if (size < 64 || *(const unsigned *)file != 0x464c457f || h->id[4] != 2 || h->id[5] != 1 ||
        h->id[6] != 1 || h->type != 2 || h->machine != 62 || h->version != 1 || h->eh != 64 ||
        h->pe != 56)
        return "FAIL ELF64 HEADER";
    if (!h->pn || h->pn > 32 || h->phoff > size || size - h->phoff < 56ULL * h->pn)
        return "FAIL ELF PROGRAM TABLE";
    unsigned executable = 0;
    for (unsigned i = 0; i < h->pn; i++) {
        const Segment *s = (const Segment *)(file + h->phoff + i * 56);
        if (s->type == 0 || s->type == 4 || s->type == 0x6474e551)
            continue;
        if (s->type != 1)
            return "FAIL UNSUPPORTED ELF SEGMENT";
        if (s->file > s->mem || s->off > size || s->file > size - s->off || s->va < BASE ||
            s->va >= BASE + (STACK - 1) * 4096 || s->mem > BASE + (STACK - 1) * 4096 - s->va ||
            (s->align > 1 && ((s->align & (s->align - 1)) || ((s->va - s->off) & (s->align - 1)))))
            return "FAIL ELF RANGE";
        if (!s->mem)
            continue;
        if (s->flags != 4 && s->flags != 5 && s->flags != 6)
            return "FAIL ELF PERMISSIONS";
        U64 off = s->va - BASE;
        for (U64 j = off / 4096; j <= (off + s->mem - 1) / 4096; j++) {
            if (pt[j])
                return "FAIL ELF OVERLAP";
            pt[j] = (U64)(ram + j * 4096) | 5 | (s->flags & 2) | ((s->flags & 1) ? 0 : nx);
        }
        for (U64 j = 0; j < s->file; j++)
            ram[off + j] = file[s->off + j];
        if ((s->flags & 1) && h->entry >= s->va && h->entry - s->va < s->file)
            executable = 1;
    }
    if (!executable)
        return "FAIL ELF ENTRY";
    for (unsigned j = STACK; j < PAGES; j++)
        pt[j] = (U64)(ram + j * 4096) | 7 | nx;
    *ip = h->entry;
    return 0;
}
