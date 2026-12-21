#pragma once
#include "pci.h"
#include "myos_log.h"
typedef LogLine NvmeLog;
int NvmeTest(const PciDevice *p, NvmeLog log);
