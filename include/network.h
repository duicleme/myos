#pragma once
#include "pci.h"
typedef void (*NetworkLog)(const char *);
int NetworkTest(NetworkLog log);

void NetworkInfo(NetworkLog log);
