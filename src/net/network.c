#include "network.h"
#include "rtl8125.h"
static PciDevice nic;
static int found;

static void Find(const PciDevice *p, void *ctx)
{
    (void)ctx;
    if (!found && p->vendor == 0x10ec && p->id == 0x8125 && p->classCode == 2 && p->subclass == 0) {
        nic = *p;
        found = 1;
    }
}

int NetworkTest(NetworkLog log)
{
    found = 0;
    PciEnumerate(Find, 0);
    if (!found) {
        log("FAIL RTL8125 NOT FOUND");
        return 0;
    }
    log("OK PCI RTL8125 10EC 8125");
    return Rtl8125Test(&nic, log);
}

void NetworkInfo(NetworkLog log)
{
    found = 0;
    PciEnumerate(Find, 0);
    if (!found) {
        log("FAIL RTL8125 NOT FOUND");
        return;
    }
    log("REALTEK RTL8125 PCI 10EC:8125");
    log(nic.isPcie ? "PCIE DEVICE" : "PCI DEVICE");
}

#include "tcpip.h"

static void FindIntel(const PciDevice *p, void *ctx)
{
    (void)ctx;
    if (!found && p->vendor == 0x8086 && p->id == 0x100e && p->classCode == 2 && !p->subclass) {
        nic = *p;
        found = 1;
    }
}

int NetworkSession(NetSession run, NetworkLog log)
{
    found = 0;
    PciEnumerate(Find, 0);
    if (found)
        return RtlSession(&nic, run, log);
    PciEnumerate(FindIntel, 0);
    if (found)
        return E1000Session(&nic, run, log);
    log("NO RTL8125 OR 82540EM");
    return 0;
}