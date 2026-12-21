#include "pci.h"
#include <intrin.h>

/* Configuration mechanism 1, segment zero, first 256 bytes.
   Single CPU; no interrupt handler uses these ports. */
static unsigned int Read(unsigned int b, unsigned int d, unsigned int f, unsigned int offset)
{
    __outdword(0xcf8, 0x80000000u | (b << 16) | (d << 11) | (f << 8) | (offset & 0xfcu));
    return __indword(0xcfc);
}

static unsigned int HasPcie(unsigned int b, unsigned int d, unsigned int f, unsigned int header)
{
    if (header > 1 || !(Read(b, d, f, 4) & 0x00100000u))
        return 0;
    unsigned int p = Read(b, d, f, 0x34) & 0xfcu;
    /* Bound traversal even if firmware exposes a malformed capability list. */
    for (unsigned int n = 0; n < 48 && p >= 0x40 && p <= 0xfc; ++n) {
        unsigned int cap = Read(b, d, f, p);
        if ((cap & 255u) == 0x10u)
            return 1;
        p = (cap >> 8) & 0xfcu;
    }
    return 0;
}

unsigned int PciEnumerate(PciVisitor visitor, void *context)
{
    unsigned int count = 0;
    unsigned int saved = __indword(0xcf8);
    for (unsigned int b = 0; b < 256; ++b) {
        for (unsigned int d = 0; d < 32; ++d) {
            if ((Read(b, d, 0, 0) & 0xffffu) == 0xffffu)
                continue;
            unsigned int functions = (Read(b, d, 0, 0x0c) & 0x00800000u) ? 8u : 1u;
            for (unsigned int f = 0; f < functions; ++f) {
                unsigned int id = Read(b, d, f, 0);
                if ((id & 0xffffu) == 0xffffu)
                    continue;
                unsigned int cls = Read(b, d, f, 8);
                PciDevice p;
                p.bus = b;
                p.device = d;
                p.function = f;
                p.vendor = id & 0xffffu;
                p.id = id >> 16;
                p.classCode = cls >> 24;
                p.subclass = (cls >> 16) & 255u;
                p.interfaceCode = (cls >> 8) & 255u;
                p.headerType = (Read(b, d, f, 0x0c) >> 16) & 0x7fu;
                p.isPcie = HasPcie(b, d, f, p.headerType);
                unsigned int bars = p.headerType == 0 ? 6u : p.headerType == 1 ? 2u : 0u;
                for (unsigned int i = 0; i < 6; ++i)
                    p.bars[i] = i < bars ? Read(b, d, f, 0x10 + 4 * i) : 0;
                ++count;
                if (visitor)
                    visitor(&p, context);
            }
        }
    }
    __outdword(0xcf8, saved);
    return count;
}

const char *PciClassName(const PciDevice *p)
{
    if (p->classCode == 1 && p->subclass == 8 && p->interfaceCode == 2)
        return "NVME";
    if (p->classCode == 12 && p->subclass == 3 && p->interfaceCode == 0x30)
        return "XHCI";
    if (p->classCode == 1 && p->subclass == 6)
        return "SATA";
    if (p->classCode == 6 && p->subclass == 4)
        return "BRIDGE";
    if (p->classCode == 6 && p->subclass == 0)
        return "HOST";
    if (p->classCode == 3)
        return "VIDEO";
    if (p->classCode == 2)
        return "NETWORK";
    if (p->classCode == 4)
        return "AUDIO";
    if (p->classCode == 1)
        return "STORAGE";
    if (p->classCode == 12 && p->subclass == 3)
        return "USB";
    return "OTHER";
}
