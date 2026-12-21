// DNS A-record requests over the current interface or a new network session.
static B dnsQuery[280];
static U dnsLen, dnsResult;

static int dnsName(const B *b, U n, U *p)
{
    U i = *p;
    while (i < n) {
        U k = b[i++];
        if (!k) {
            *p = i;
            return 1;
        }
        if ((k & 192) == 192) {
            if (i >= n || (((k & 63) << 8) | b[i]) >= n)
                return 0;
            *p = i + 1;
            return 1;
        }
        if (k > 63 || k > n - i)
            return 0;
        i += k;
    }
    return 0;
}

static U dnsAnswer(const B *b, U n)
{
    if (n < 12 || get16(b) != get16(dnsQuery) || (get16(b + 2) & 0xfa0f) != 0x8000 ||
        get16(b + 4) != 1)
        return 0;
    U p = 12;
    if (!dnsName(b, n, &p) || p + 4 > n || p + 4 != dnsLen ||
        !equal(b + 12, dnsQuery + 12, dnsLen - 12))
        return 0;
    p += 4;
    for (U i = 0; i < get16(b + 6); i++) {
        if (!dnsName(b, n, &p) || p + 10 > n)
            return 0;
        U t = get16(b + p), cl = get16(b + p + 2), k = get16(b + p + 8);
        p += 10;
        if (k > n - p)
            return 0;
        if (t == 1 && cl == 1 && k == 4)
            return get32(b + p);
        p += k;
    }
    return 0;
}

static int dnsSession(NetLink *l, NetworkLog log)
{
    if (!resolveArp(l, cfg.dns)) {
        log("DNS ARP FAILED");
        return 0;
    }
    U port = 49152 + (serial & 16383);
    for (U i = 0; i < 3; i++) {
        U n = packet(&local, cfg.dns, UDP, port, 53, 0, 0, 0, dnsQuery, dnsLen);
        if (!l->send(local.frame, n))
            return 0;
        start();
        while (!expired()) {
            n = l->receive(incoming);
            if (!n)
                continue;
            Segment s;
            U out;
            int ok = parse(&local, incoming, n, &s, &out);
            if (out)
                l->send(local.frame, out);
            if (ok && s.src == cfg.dns && s.proto == UDP && s.sport == 53 && s.port == port &&
                (dnsResult = dnsAnswer(s.body, s.len)) != 0)
                return 1;
        }
    }
    log("DNS TIMEOUT / NO A RECORD");
    return 0;
}

static U resolveOn(NetLink *link, const char *name, NetworkLog log)
{
    const char *p = name;
    U ip;
    if (address(&p, &ip) && !*p)
        return ip;
    if (!cfg.dns) {
        log("NO DNS SERVER / DHCP OR DNSSET");
        return 0;
    }
    zero(dnsQuery, sizeof dnsQuery);
    put16(dnsQuery, ++serial);
    put16(dnsQuery + 2, 256);
    put16(dnsQuery + 4, 1);
    U i = 12;
    while (*name) {
        U j = i++;
        while (*name && *name != '.') {
            if (i >= 265 || i - j > 63)
                return 0;
            char c = *name++;
            if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                  c == '-'))
                return 0;
            if (c >= 'A' && c <= 'Z')
                c += 32;
            dnsQuery[i++] = (B)c;
        }
        if (i == j + 1)
            return 0;
        dnsQuery[j] = (B)(i - j - 1);
        if (*name)
            name++;
    }
    dnsQuery[i++] = 0;
    put16(dnsQuery + i, 1);
    put16(dnsQuery + i + 2, 1);
    dnsLen = i + 4;
    dnsResult = 0;
    if (!(link ? dnsSession(link, log) : NetworkSession(dnsSession, log)))
        return 0;
    return dnsResult;
}

static U resolve(const char *name, NetworkLog log)
{
    return resolveOn(0, name, log);
}
