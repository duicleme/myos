// DHCP requests, reply validation and address configuration.
static U xid, offer, server;
static B dhcp[300];

static int dhcpRead(NetLink *l, U wanted, Config *c)
{
    start();
    while (!expired()) {
        U n = l->receive(incoming);
        const B *ip = incoming + 14, *u = ip + 20, *b = u + 8;
        if (n < 282 || n > 1514 || get16(incoming + 12) != 0x800 || ip[0] != 0x45 || ip[9] != UDP ||
            sum(ip, 20, 0) || get16(ip + 6) & 0xbfff)
            continue;
        U total = get16(ip + 2), ul = get16(u + 4);
        if (total > n - 14 || total < 268 || ul != total - 20 || get16(u) != 67 ||
            get16(u + 2) != 68 || (get16(u + 6) && sum(u, ul, pseudo(ip, ul))))
            continue;
        if (b[0] != 2 || b[1] != 1 || b[2] != 6 || get32(b + 4) != xid ||
            !equal(b + 28, l->mac, 6) || get32(b + 236) != 0x63825363)
            continue;
        U type = 0, sv = 0;
        Config tmp = {0};
        tmp.ip = get32(b + 16);
        for (U i = 240; i < ul - 8;) {
            U tag = b[i++];
            if (tag == 255)
                break;
            if (!tag)
                continue;
            if (i >= ul - 8)
                break;
            U k = b[i++];
            if (k > ul - 8 - i)
                break;
            if (tag == 53 && k == 1)
                type = b[i];
            if (tag == 54 && k == 4)
                sv = get32(b + i);
            if (tag == 1 && k == 4)
                tmp.mask = get32(b + i);
            if (tag == 3 && k >= 4)
                tmp.gw = get32(b + i);
            if (tag == 6 && k >= 4)
                tmp.dns = get32(b + i);
            i += k;
        }
        if (type == wanted && sv && tmp.ip && (wanted == 2 || (sv == server && tmp.ip == offer))) {
            *c = tmp;
            server = sv;
            return 1;
        }
    }
    return 0;
}

static int dhcpSend(NetLink *l, U type)
{
    zero(dhcp, sizeof dhcp);
    dhcp[0] = 1;
    dhcp[1] = 1;
    dhcp[2] = 6;
    put32(dhcp + 4, xid);
    dhcp[10] = 128;
    copy(dhcp + 28, l->mac, 6);
    put32(dhcp + 236, 0x63825363);
    U i = 240;
    dhcp[i++] = 53;
    dhcp[i++] = 1;
    dhcp[i++] = (B)type;
    if (type == 3) {
        dhcp[i++] = 50;
        dhcp[i++] = 4;
        put32(dhcp + i, offer);
        i += 4;
        dhcp[i++] = 54;
        dhcp[i++] = 4;
        put32(dhcp + i, server);
        i += 4;
    }
    dhcp[i++] = 55;
    dhcp[i++] = 3;
    dhcp[i++] = 1;
    dhcp[i++] = 3;
    dhcp[i++] = 6;
    dhcp[i] = 255;
    return l->send(local.frame,
                   packet(&local, 0xffffffffu, UDP, 68, 67, 0, 0, 0, dhcp, sizeof dhcp));
}

static void macLog(NetLink *l, NetworkLog log)
{
    char b[] = "MAC 00:00:00:00:00:00";
    for (U i = 0; i < 6; i++) {
        b[4 + i * 3] = "0123456789ABCDEF"[l->mac[i] >> 4];
        b[5 + i * 3] = "0123456789ABCDEF"[l->mac[i] & 15];
    }
    log(b);
}

static int dhcpSession(NetLink *l, NetworkLog log)
{
    Config c = {0};
    local.cfg = c;
    copy(local.mac, l->mac, 6);
    copy(local.neighbor, broadcast, 6);
    local.ready = 1;
    xid = serial += 65539;
#ifndef HOST_TEST
    xid ^= (U)__rdtsc();
#endif
    macLog(l, log);
    log("DHCP DISCOVER");
    for (U i = 0; i < 3; i++)
        if (dhcpSend(l, 1) && dhcpRead(l, 2, &c)) {
            offer = c.ip;
            log("DHCP OFFER");
            goto request;
        }
    log("DHCP OFFER TIMEOUT");
    return 0;
request:
    for (U i = 0; i < 3; i++)
        if (dhcpSend(l, 3) && dhcpRead(l, 5, &c)) {
            if (!c.mask || (~c.mask & (~c.mask + 1)) || !station(c, c.ip) ||
                (c.gw && (!station(c, c.gw) || ((c.ip ^ c.gw) & c.mask))))
                break;
            cfg = c;
            log("DHCP ACK / PASS");
            return 1;
        }
    log("DHCP ACK FAILED");
    return 0;
}
