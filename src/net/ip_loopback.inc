// Loopback peer and IPTEST. No physical NIC is required.
// Isolated peer for deterministic tests. No device access.
static B queued[1514];
static U queuedN, peerSeq, peerAck, closed, drop, peerState;

static int push(const B *f, U n)
{
    Segment s;
    U out;
    if (queuedN)
        return 0;
    if (parse(&peer, f, n, &s, &out)) {
        copy(peer.neighbor, f + 6, 6);
        peer.ready = 1;
        if (s.proto == UDP)
            out = packet(&peer, s.src, UDP, s.port, s.sport, 0, 0, 0, s.body, s.len);
        if (s.proto == TCP) {
            if (s.flags == SYN) {
                if (drop) {
                    drop = 0;
                    return 1;
                }
                peerSeq = 700;
                peerAck = s.seq + 1;
                peerState = 1;
                out =
                    packet(&peer, s.src, TCP, s.port, s.sport, peerSeq++, peerAck, SYN | ACK, 0, 0);
            } else if (s.seq == peerAck && s.ack == peerSeq && (s.flags & ACK)) {
                if (peerState == 1 && !s.len)
                    peerState = 2;
                else if (peerState == 2 && s.len) {
                    peerAck += s.len;
                    out = packet(&peer, s.src, TCP, s.port, s.sport, peerSeq, peerAck, PSH | ACK,
                                 s.body, s.len);
                    peerSeq += s.len;
                    peerState = 3;
                } else if (peerState == 3 && (s.flags & FIN)) {
                    out = packet(&peer, s.src, TCP, s.port, s.sport, peerSeq++, ++peerAck,
                                 ACK | FIN, 0, 0);
                    peerState = 4;
                } else if (peerState == 4 && s.flags == ACK)
                    closed = 1;
            }
        }
    }
    queuedN = out;
    copy(queued, peer.frame, out);
    return 1;
}

static U pop(B *p)
{
    U n = queuedN;
    copy(p, queued, n);
    queuedN = 0;
    return n;
}

static int self(NetworkLog log)
{
    NetLink link = {{2, 0, 0, 0, 0, 1}, push, pop};
    local.cfg = (Config){0xc0000201, 0xffffff00, 0, 0};
    peer.cfg = local.cfg;
    peer.cfg.ip++;
    copy(peer.mac, link.mac, 6);
    peer.mac[5] = 2;
    q.dst = peer.cfg.ip;
    q.len = 7;
    copy(q.data, (const B *)"MyOS 31", 7);
    queuedN = closed = peerState = 0;
    drop = 1;
    log("31 / ISOLATED TWO HOST TEST");
    q.proto = ICMP;
    q.port = 1;
    if (!transfer(&link, log))
        return 0;
    q.proto = UDP;
    q.port = 7;
    if (!transfer(&link, log))
        return 0;
    q.proto = TCP;
    if (!transfer(&link, log) || !closed)
        return 0;
    U n = build(ACK | PSH, 1), out;
    Segment s;
    if (!parse(&peer, local.frame, n, &s, &out))
        return 0;
    local.frame[54] ^= 1;
    if (parse(&peer, local.frame, n, &s, &out))
        return 0;
    log("PASS ARP / SYN RETRY / CHECKSUM");
    return 1;
}
