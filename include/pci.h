#ifndef PCI_H
#define PCI_H

typedef struct {
    unsigned int bus, device, function;
    unsigned int vendor, id, classCode, subclass, interfaceCode;
    unsigned int headerType, isPcie;
    unsigned int bars[6]; /* Raw BAR registers; no sizing writes. */
} PciDevice;

typedef void (*PciVisitor)(const PciDevice *device, void *context);
unsigned int PciEnumerate(PciVisitor visitor, void *context);
const char *PciClassName(const PciDevice *device);
#endif
