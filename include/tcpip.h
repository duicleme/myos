#pragma once
#include "network.h"
typedef unsigned char Octet;
typedef unsigned Word32;

typedef struct {
    Octet mac[6];
    int (*send)(const Octet *, unsigned);
    unsigned (*receive)(Octet *);
} NetLink;

typedef int (*NetSession)(NetLink *, NetworkLog);
int NetworkSession(NetSession run, NetworkLog log);
int RtlSession(const PciDevice *, NetSession, NetworkLog);
int E1000Session(const PciDevice *, NetSession, NetworkLog);
int IpCommand(const char *line, NetworkLog log);

int IpTcpRequest(Word32 dst, unsigned port, const Octet *data, unsigned len, NetworkLog log);
