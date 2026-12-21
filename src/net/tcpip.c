// MyOS 31. One foreground client, no IP fragments, one outstanding TCP segment.
#include "tcpip.h"
typedef Octet B;
typedef Word32 U;

enum { ICMP = 1, TCP = 6, UDP = 17, FIN = 1, SYN = 2, RST = 4, PSH = 8, ACK = 16 };

typedef struct {
    U ip, mask, gw, dns;
} Config;

typedef struct {
    Config cfg;
    B mac[6], neighbor[6], frame[1514];
    U hop, ident, ready;
} Host;

static Config cfg;
static Host local, peer;

static U get16(const B *p)
{
    return (p[0] << 8) | p[1];
}

static U get32(const B *p)
{
    return (get16(p) << 16) | get16(p + 2);
}

static void put16(B *p, U v)
{
    p[0] = (B)(v >> 8);
    p[1] = (B)v;
}

static void put32(B *p, U v)
{
    put16(p, v >> 16);
    put16(p + 2, v);
}

static void copy(B *d, const B *s, U n)
{
    while (n--)
        *d++ = *s++;
}

static int equal(const B *a, const B *b, U n)
{
    while (n--)
        if (*a++ != *b++)
            return 0;
    return 1;
}

static void zero(B *p, U n)
{
    while (n--)
        *p++ = 0;
}

static U sum(const B *p, U n, U v)
{
    while (n >= 2) {
        v += get16(p);
        p += 2;
        n -= 2;
    }
    if (n)
        v += *p << 8;
    while (v >> 16)
        v = (v & 65535) + (v >> 16);
    return v ^ 65535;
}

static U pseudo(const B *ip, U n)
{
    return get16(ip + 12) + get16(ip + 14) + get16(ip + 16) + get16(ip + 18) + ip[9] + n;
}

static U route(Config c, U dst)
{
    return ((dst ^ c.ip) & c.mask) ? c.gw : dst;
}

static U ether(Host *h, const B *to, U type, U len)
{
    B *f = h->frame;
    copy(f, to, 6);
    copy(f + 6, h->mac, 6);
    put16(f + 12, type);
    if (len < 60) {
        zero(f + len, 60 - len);
        len = 60;
    }
    return len;
}

static const B broadcast[6] = {255, 255, 255, 255, 255, 255};

static U arp(Host *h, U target, const B *to)
{
    B *a = h->frame + 14;
    put32(a, 0x00010800);
    put16(a + 4, 0x0604);
    put16(a + 6, to ? 2 : 1);
    copy(a + 8, h->mac, 6);
    put32(a + 14, h->cfg.ip);
    if (to)
        copy(a + 18, to, 6);
    else
        zero(a + 18, 6);
    put32(a + 24, target);
    return ether(h, to ? to : broadcast, 0x806, 42);
}

static U packet(Host *h, U dst, U proto, U sport, U port, U seq, U ack, U flags, const B *msg,
                U len)
{
    U head = proto == TCP ? ((flags & SYN) ? 24 : 20) : 8, n = head + len;
    if (!h->ready || len > 1400)
        return 0;
    B *ip = h->frame + 14, *p = ip + 20;
    zero(ip, 20 + head);
    ip[0] = 0x45;
    put16(ip + 2, 20 + n);
    put16(ip + 4, ++h->ident);
    ip[6] = 64;
    ip[8] = 64;
    ip[9] = (B)proto;
    put32(ip + 12, h->cfg.ip);
    put32(ip + 16, dst);
    put16(ip + 10, sum(ip, 20, 0));
    copy(p + head, msg, len);
    if (proto == ICMP) {
        p[0] = (B)flags;
        put16(p + 4, sport);
        put16(p + 6, port);
        put16(p + 2, sum(p, n, 0));
    } else {
        put16(p, sport);
        put16(p + 2, port);
        if (proto == UDP) {
            put16(p + 4, n);
            U v = sum(p, n, pseudo(ip, n));
            put16(p + 6, v ? v : 65535);
        } else {
            put32(p + 4, seq);
            put32(p + 8, ack);
            p[12] = (B)(head * 4);
            p[13] = (B)flags;
            put16(p + 14, 4096);
            if (flags & SYN)
                put32(p + 20, 0x02040578);
            put16(p + 16, sum(p, n, pseudo(ip, n)));
        }
    }
    return ether(h, h->neighbor, 0x800, 34 + n);
}

typedef struct {
    U src, proto, sport, port, seq, ack, flags, len, window;
    const B *body;
} Segment;

// A positive result is a segment. ARP replies and echo replies are returned in out.
static int parse(Host *h, const B *f, U size, Segment *s, U *out)
{
    *out = 0;
    if (size < 14 || size > 1514 || (f[6] & 1))
        return 0;
    const B *ip = f + 14;
    if (get16(f + 12) == 0x806) {
        if (size < 42 || (!equal(f, h->mac, 6) && !equal(f, broadcast, 6)) ||
            get32(ip) != 0x10800 || get16(ip + 4) != 0x604 || get32(ip + 24) != h->cfg.ip ||
            !equal(f + 6, ip + 8, 6))
            return 0;
        U src = get32(ip + 14);
        if (get16(ip + 6) == 1)
            *out = arp(h, src, f + 6);
        if (get16(ip + 6) == 2 && src == h->hop && equal(ip + 18, h->mac, 6)) {
            copy(h->neighbor, f + 6, 6);
            h->ready = 1;
        }
        return 0;
    }
    if (size < 34 || get16(f + 12) != 0x800 || !equal(f, h->mac, 6) || (ip[0] >> 4) != 4)
        return 0;
    U ih = (ip[0] & 15) * 4, n = get16(ip + 2);
    if (ih < 20 || n < ih + 8 || n > size - 14 || !ip[8] || (get16(ip + 6) & 0xbfff) ||
        get32(ip + 16) != h->cfg.ip || sum(ip, ih, 0))
        return 0;
    const B *p = ip + ih;
    n -= ih;
    s->src = get32(ip + 12);
    s->proto = ip[9];
    s->seq = s->ack = s->flags = 0;
    U head = 8;
    if (s->proto == ICMP) {
        if (sum(p, n, 0) || p[1])
            return 0;
        s->sport = get16(p + 4);
        s->port = get16(p + 6);
        if (*p == 8) {
            B saved[6];
            copy(saved, h->neighbor, 6);
            U ready = h->ready;
            h->ready = 1;
            copy(h->neighbor, f + 6, 6);
            *out = packet(h, s->src, ICMP, s->sport, s->port, 0, 0, 0, p + 8, n - 8);
            copy(h->neighbor, saved, 6);
            h->ready = ready;
        }
        if (*p)
            return 0;
    } else {
        s->sport = get16(p);
        s->port = get16(p + 2);
        if (s->proto == UDP) {
            if (get16(p + 4) != n || (get16(p + 6) && sum(p, n, pseudo(ip, n))))
                return 0;
        } else if (s->proto == TCP) {
            if (n < 20 || sum(p, n, pseudo(ip, n)))
                return 0;
            head = (p[12] >> 4) * 4;
            if (head < 20 || head > n)
                return 0;
            s->seq = get32(p + 4);
            s->ack = get32(p + 8);
            s->flags = p[13];
            s->window = get16(p + 14);
        } else
            return 0;
    }
    s->body = p + head;
    s->len = n - head;
    return 1;
}

// Single connection. Keep the unacknowledged frame separate from ARP and pure ACKs.
typedef struct {
    U dst, port, src, proto, seq, ack, received, len;
    B data[513];
} Request;

static Request q;
static B incoming[1514], pending[1514];
static U serial = 154321;
#include "fat32.h"
#include "http_response.inc"
#ifndef HOST_TEST
#include <intrin.h>
extern volatile unsigned long long TimerTicks;
static unsigned long long startTick, startCycles;

static void start(void)
{
    startTick = TimerTicks;
    startCycles = __rdtsc();
}

static int expired(void)
{
    return TimerTicks - startTick >= 500 || __rdtsc() - startCycles > 20000000000ULL;
}
#else
static U ticks;

static void start(void)
{
    ticks = 0;
}

static int expired(void)
{
    return ticks++ > 12;
}
#endif
/* Only completed transfers use this short close grace period. */
static int probeExpired(U attempt)
{
#ifdef HOST_TEST
    (void)attempt;
    return expired();
#else
    U seconds = attempt < 3 ? (1u << attempt) : 5u;
    return TimerTicks - startTick >= 100ULL * seconds ||
           __rdtsc() - startCycles >= 4000000000ULL * seconds;
#endif
}

static int closeExpired(void)
{
#ifdef HOST_TEST
    return expired();
#else
    return TimerTicks - startTick >= 25 || __rdtsc() - startCycles >= 1000000000ULL;
#endif
}

static U build(U flags, int payload)
{
    return packet(&local, q.dst, q.proto, q.src, q.port, q.seq, q.ack, flags, q.data,
                  payload ? q.len : 0);
}

static int transfer(NetLink *l, NetworkLog log)
{
    Host *h = &local;
    copy(h->mac, l->mac, 6);
    h->ready = 0;
    h->hop = route(h->cfg, q.dst);
    if (!h->hop) {
        log("NO ROUTE - CHECK GATEWAY");
        return 0;
    }
    U stage = 0, len = arp(h, h->hop, 0), tries = 0;
    q.received = 0;
    q.ack = 0;
    q.seq = (serial += 65539);
    q.src = 49152 + (serial & 16383);
    copy(pending, h->frame, len);
    while (tries++ < 3) {
        if (!len || !l->send(pending, len)) {
            log("TX FAILED");
            return 0;
        }
        U previous = stage;
        start();
        while (!expired()) {
            U n = l->receive(incoming);
            if (!n)
                continue;
            Segment s;
            U out;
            int valid = parse(h, incoming, n, &s, &out);
            if (out && !l->send(h->frame, out))
                return 0;
            if (!stage && h->ready) {
                stage = 1;
                len = build(q.proto == TCP ? SYN : 8, q.proto != TCP);
                break;
            }
            if (!stage || !valid || s.src != q.dst || s.proto != q.proto)
                continue;
            if (q.proto == ICMP) {
                if (s.sport != q.src || s.port != q.port)
                    continue;
            } else if (s.sport != q.port || s.port != q.src)
                continue;
            if (q.proto != TCP) {
                if (s.len != q.len || !equal(s.body, q.data, q.len))
                    continue;
                log(q.proto == ICMP ? "ICMP ECHO REPLY" : "UDP ECHO VERIFIED");
                return 1;
            }
            if ((s.flags & RST) && ((s.flags & ACK) ? s.ack == q.seq + 1 : s.seq == q.ack)) {
                log("TCP RESET");
                return 0;
            }
            if (!(s.flags & ACK))
                continue;
            if (stage == 1) {
                if ((s.flags & (SYN | FIN | RST)) != SYN || s.ack != q.seq + 1 || s.len)
                    continue;
                q.seq++;
                q.ack = s.seq + 1;
                if (!l->send(h->frame, build(ACK, 0)))
                    return 0;
                stage = 2;
                len = build(ACK | PSH, 1);
                break;
            }
            if (s.flags & (SYN | RST))
                continue;
            if (s.seq != q.ack) {
                if (!l->send(h->frame, build(ACK, 0)))
                    return 0;
                continue;
            }
            if (stage == 2) {
                if (s.ack != q.seq + q.len)
                    continue;
                if (s.len > q.len - q.received || !equal(s.body, q.data + q.received, s.len)) {
                    log("TCP ECHO MISMATCH");
                    return 0;
                }
                q.received += s.len;
                q.ack += s.len;
                if (s.flags & FIN) {
                    q.ack++;
                    if (q.received != q.len)
                        return 0;
                }
                if (q.received < q.len) {
                    if (s.len && !l->send(h->frame, build(ACK, 0)))
                        return 0;
                    continue;
                }
                q.seq += q.len;
                stage = (s.flags & FIN) ? 4 : 3;
                len = build(ACK | FIN, 0);
                break;
            }
            if (s.len || (s.ack != q.seq + 1 && s.ack != q.seq))
                continue;
            if ((s.flags & FIN) && stage == 3) {
                q.ack++;
                stage = 4;
            }
            if (s.ack == q.seq + 1 && stage == 4) {
                q.seq++;
                if (!l->send(h->frame, build(ACK, 0)))
                    return 0;
                log("TCP ECHO VERIFIED / CLOSED");
                return 1;
            }
            if (stage == 4 && !l->send(h->frame, build(ACK, 0)))
                return 0;
        }
        if (stage != previous && !(previous == 3 && stage == 4)) {
            copy(pending, h->frame, len);
            tries = 0;
        }
    }
    log(!stage ? "ARP TIMEOUT" : stage >= 3 ? "TCP CLOSE TIMEOUT" : "REPLY TIMEOUT");
    return 0;
}

#include "ip_loopback.inc"

static int match(const char **p, const char *name)
{
    const char *s = *p;
    while (*name && *name == *s) {
        s++;
        name++;
    }
    if (*name || (*s && *s != ' '))
        return 0;
    while (*s == ' ')
        s++;
    *p = s;
    return 1;
}

static int num(const char **p, U max, U *v)
{
    const char *s = *p;
    *v = 0;
    if (*s < '0' || *s > '9')
        return 0;
    while (*s >= '0' && *s <= '9') {
        *v = *v * 10 + (*s++ - '0');
        if (*v > max)
            return 0;
    }
    *p = s;
    return 1;
}

static int address(const char **p, U *v)
{
    U a;
    *v = 0;
    for (int i = 0; i < 4; i++) {
        if (i && *(*p)++ != '.')
            return 0;
        if (!num(p, 255, &a))
            return 0;
        *v = (*v << 8) | a;
    }
    if (**p && **p != ' ')
        return 0;
    while (**p == ' ')
        (*p)++;
    return 1;
}

static int unicast(U v)
{
    return (v >> 24) > 0 && (v >> 24) != 127 && (v >> 24) < 224;
}

static int station(Config c, U ip)
{
    return unicast(ip) && (ip & ~c.mask) && ((ip | c.mask) != 0xffffffffu);
}

static void show(NetworkLog log, const char *label, U v)
{
    char b[40], *p = b;
    while (*label)
        *p++ = *label++;
    for (int i = 3; i >= 0; i--) {
        U a = (v >> (8 * i)) & 255;
        if (a >= 100)
            *p++ = (char)('0' + a / 100);
        if (a >= 10)
            *p++ = (char)('0' + a / 10 % 10);
        *p++ = (char)('0' + a % 10);
        if (i)
            *p++ = '.';
    }
    *p = 0;
    log(b);
}

#include "dhcp.inc"

static int fstep(void);

static int resolveArp(NetLink *l, U dst)
{
    local.cfg = cfg;
    copy(local.mac, l->mac, 6);
    local.ready = 0;
    zero(local.neighbor, 6);
    local.hop = route(cfg, dst);
    if (!local.hop)
        return 0;
    for (U i = 0; i < 4; i++) {
        U n = arp(&local, local.hop, 0);
        /* Even a TX timeout can mean DMA completed late. Keep polling. */
        (void)l->send(local.frame, n);
        start();
        while (!probeExpired(i)) {
            if (!fstep())
                return 0;
            n = l->receive(incoming);
            if (!n)
                continue;
            Segment s;
            U out;
            parse(&local, incoming, n, &s, &out);
            if (out)
                (void)l->send(local.frame, out);
            if (local.ready)
                return 1;
        }
    }
    return 0;
}

static int netProbe(NetLink *l, NetworkLog log)
{
    macLog(l, log);
    if (!cfg.gw) {
        log("SET IP OR DHCP FIRST");
        return 0;
    }
    if (!resolveArp(l, cfg.gw)) {
        log("LAN ARP TIMEOUT");
        return 0;
    }
    log("LAN TX RX / ARP PASS");
    return 1;
}

#include "dns.inc"

int IpTcpRequest(Word32 dst, unsigned port, const Octet *data, unsigned len, NetworkLog log)
{
    if (!cfg.ip || !unicast(dst) || !port || port > 65535 || !data || !len || len > 512)
        return 0;
    q.dst = dst;
    q.port = port;
    q.proto = TCP;
    q.len = len;
    copy(q.data, data, len);
    local.cfg = cfg;
    return NetworkSession(transfer, log);
}

static int netDebug;
#include "https.inc"
#include "ftp.inc"

int IpCommand(const char *line, NetworkLog log)
{
    if (match(&line, "NETDEBUG")) {
        if (match(&line, "ON"))
            netDebug = 1;
        else if (match(&line, "OFF"))
            netDebug = 0;
        log(netDebug ? "NETDEBUG ON" : "NETDEBUG OFF");
        return 1;
    }
    if (match(&line, "DHCP")) {
        if (!NetworkSession(dhcpSession, log))
            log("DHCP FAILED");
        return 1;
    }
    if (match(&line, "LANTEST")) {
        if (!NetworkSession(netProbe, log))
            log("LAN TEST FAILED");
        return 1;
    }
    if (match(&line, "DNSSET")) {
        U v;
        if (address(&line, &v) && !*line && unicast(v))
            cfg.dns = v;
        else
            log("INVALID DNS IP");
        return 1;
    }
    if (match(&line, "NSLOOKUP")) {
        U v = resolve(line, log);
        if (v)
            show(log, "DNS A   ", v);
        else
            log("LOOKUP FAILED");
        return 1;
    }
    if (match(&line, "HTTPSGET")) {
        if (!cfg.ip)
            log("RUN DHCP FIRST");
        else if (!httpsGet(line, log))
            log("HTTPS FAILED");
        return 1;
    }
    if (match(&line, "HTTPGET")) {
        if (!cfg.ip || !httpGet(line, log))
            log("HTTP FAILED");
        return 1;
    }
    if (match(&line, "NETSTAT")) {
        log("NO PERSISTENT SOCKETS / FOREGROUND CLIENT");
        return 1;
    }
    if (match(&line, "IPTEST")) {
        log(self(log) ? "IPTEST PASS" : "IPTEST FAIL");
        return 1;
    }
    if (match(&line, "IPHELP")) {
        log("IPTEST  IPCONFIG  IPSET IP MASK GW");
        log("PING IP   UDP IP PORT TEXT");
        log("TCP / TCPTEST IP PORT TEXT (ECHO)");
        log("DHCP LANTEST DNSSET IP NSLOOKUP HOST");
        log("HTTPSGET HOST/PATH [OUTPUT FILE]");
        log("HTTPGET HTTP://HOST/PATH [OUTPUT FILE]");
        log("NETSTAT / OUTPUT FILE CREATE ONLY");
        return 1;
    }
    if (match(&line, "IPSET")) {
        Config c = {0};
        if (!address(&line, &c.ip) || !address(&line, &c.mask) || !address(&line, &c.gw) || *line ||
            !c.mask || (~c.mask & (~c.mask + 1)) || !station(c, c.ip) ||
            (c.gw && (!station(c, c.gw) || c.gw == c.ip || ((c.ip ^ c.gw) & c.mask)))) {
            log("INVALID IP / MASK / GATEWAY");
            return 1;
        }
        cfg = c;
    } else if (!match(&line, "IPCONFIG")) {
        if (match(&line, "PING"))
            q.proto = ICMP;
        else if (match(&line, "TCP") || match(&line, "TCPTEST"))
            q.proto = TCP;
        else if (match(&line, "UDP"))
            q.proto = UDP;
        else
            return 0;
        if (!cfg.ip) {
            log("USE IPSET FIRST / IPHELP");
            return 1;
        }
        if (!address(&line, &q.dst) || !unicast(q.dst) || q.dst == cfg.ip ||
            (route(cfg, q.dst) == q.dst && !station(cfg, q.dst)))
            goto bad;
        if (q.proto == ICMP) {
            if (*line)
                goto bad;
            q.port = 1;
            line = "MyOS 31";
        } else {
            if (!num(&line, 65535, &q.port) || !q.port || *line != ' ')
                goto bad;
            while (*line == ' ')
                line++;
        }
        q.len = 0;
        while (*line && q.len < 512)
            q.data[q.len++] = (B)*line++;
        if (*line || !q.len)
            goto bad;
        local.cfg = cfg;
#ifndef HOST_TEST
        serial ^= (U)__rdtsc();
#endif
        show(log, "TARGET ", q.dst);
        if (!(q.proto == TCP ? IpTcpRequest(q.dst, q.port, q.data, q.len, log)
                             : NetworkSession(transfer, log)))
            log("NETWORK REQUEST FAILED");
        return 1;
    bad:
        log("CHECK IPHELP / TEXT 1-512 BYTES");
        return 1;
    }
    if (!cfg.ip) {
        log("IP NOT SET / IPHELP");
        return 1;
    }
    show(log, "IPv4    ", cfg.ip);
    show(log, "MASK    ", cfg.mask);
    show(log, "GATEWAY ", cfg.gw);
    show(log, "DNS     ", cfg.dns);
    return 1;
}
