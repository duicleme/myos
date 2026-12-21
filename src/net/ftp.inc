// Passive-mode FTP, two independently sequenced TCP connections on one NIC session.
#include "ftp.h"
#define FSOCK_CAP 16384u
#define FTP_SYN_TRIES 3u
#define FTP_CONNECT_TRIES 2u

typedef struct {
    U sport, port, seq, ack, acked, window, pos, end;
    int open, established, fin, failed, closing, ackPending;
    U rxFrames, rxMatch, rxRejected, synAcks, badHandshake, txBusy;
    B buf[FSOCK_CAP];
} FSocket;

static FSocket fc, fd;
static FtpPulse pulse;
static U fbytes, ftotal;
static int fknown, fcanceled;

void FtpSetPulse(FtpPulse fn)
{
    pulse = fn;
    fbytes = ftotal = 0;
    fknown = fcanceled = 0;
}

static int fstep(void)
{
    if (!fcanceled && pulse && pulse(fbytes, ftotal, fknown))
        fcanceled = 1;
    if (fcanceled) {
        fc.failed = fd.failed = 1;
        return 0;
    }
    return 1;
}

static NetLink *flink;
static U fip;
#ifndef HOST_TEST
static int fseeded;
#endif
static NetworkLog flog;

static void fsay(const char *msg)
{
    flog(msg);
}

static int fsend(FSocket *s, U flags, const B *data, U n)
{
    U size = packet(&local, fip, TCP, s->sport, s->port, s->seq, s->ack, flags, data, n);
    if (!size)
        return 0;
    B *ip = local.frame + 14, *tcp = ip + 20;
    put16(tcp + 14, FSOCK_CAP - (s->end - s->pos));
    put16(tcp + 16, 0);
    U len = get16(ip + 2) - 20;
    put16(tcp + 16, sum(tcp, len, pseudo(ip, len)));
    return flink->send(local.frame, size);
}

static void fcompact(FSocket *s)
{
    if (s->pos) {
        for (U i = s->pos; i < s->end; i++)
            s->buf[i - s->pos] = s->buf[i];
        s->end -= s->pos;
        s->pos = 0;
    }
}

// Count even rejected packets for diagnostics, without ever accepting them.
static int frawMatch(const FSocket *s, const B *f, U n)
{
    if (!s->open || s->established || n < 38 || n > 1514 || get16(f + 12) != 0x800)
        return 0;
    const B *ip = f + 14;
    U ih = (ip[0] & 15u) * 4u;
    if ((ip[0] >> 4) != 4 || ih < 20 || n < 14 + ih + 4 || ip[9] != TCP || get32(ip + 12) != fip ||
        get32(ip + 16) != local.cfg.ip)
        return 0;
    return get16(ip + ih) == s->port && get16(ip + ih + 2) == s->sport;
}

static void fcountRx(FSocket *s, U n, int valid)
{
    if (!s->open || s->established)
        return;
    s->rxFrames++;
    if (frawMatch(s, incoming, n)) {
        s->rxMatch++;
        if (!valid)
            s->rxRejected++;
    }
}

static void fpoll(void)
{
    if (!fstep())
        return;
    U n = flink->receive(incoming), out;
    Segment p;
    if (!n)
        return;
    int ok = parse(&local, incoming, n, &p, &out);
    if (out)
        (void)flink->send(local.frame, out);
    fcountRx(&fc, n, ok);
    fcountRx(&fd, n, ok);
    if (!ok || p.src != fip || p.proto != TCP)
        return;
    FSocket *s = 0;
    if (fc.open && p.port == fc.sport && p.sport == fc.port)
        s = &fc;
    else if (fd.open && p.port == fd.sport && p.sport == fd.port)
        s = &fd;
    if (!s)
        return;
    if (!s->established) {
        if ((p.flags & (SYN | ACK)) == (SYN | ACK))
            s->synAcks++;
        if ((p.flags & (SYN | ACK | RST | FIN)) == (SYN | ACK) && p.ack == s->seq + 1 && !p.len) {
            s->seq++;
            s->acked = s->seq;
            s->ack = p.seq + 1;
            s->window = p.window;
            s->established = 1;
            // A DMA timeout is inconclusive. The duplicate SYN-ACK path below
            // sends the final ACK again if the server has not received it.
            if (!fsend(s, ACK, 0, 0)) {
                s->txBusy++;
                s->ackPending = 1;
            }
        } else if ((p.flags & (RST | ACK)) == (RST | ACK) && p.ack == s->seq + 1)
            s->failed = 1;
        else
            s->badHandshake++;
        return;
    }
    if (p.flags & RST) {
        if (p.seq == s->ack)
            s->failed = 1;
        return;
    }
    if (p.flags & SYN) {
        if ((p.flags & (ACK | FIN)) == ACK && p.seq + 1 == s->ack && p.ack == s->acked)
            s->ackPending = !fsend(s, ACK, 0, 0);
        return;
    }
    if (!(p.flags & ACK))
        return;
    // At most one segment outstanding. Ignore acknowledgments for unsent data.
    if ((int)(p.ack - s->acked) >= 0 && (int)(p.ack - s->seq) <= 0) {
        s->acked = p.ack;
        s->window = p.window;
    }
    if (p.len || (p.flags & FIN)) {
        U skip = s->ack - p.seq;
        if (!s->fin && skip <= p.len) {
            U bytes = p.len - skip;
            fcompact(s);
            if (bytes <= FSOCK_CAP - s->end) {
                copy(s->buf + s->end, p.body + skip, bytes);
                s->end += bytes;
                s->ack += bytes;
                if (p.flags & FIN) {
                    s->fin = 1;
                    s->ack++;
                }
            }
        }
        (void)fsend(s, ACK, 0, 0);
    }
}

// PIT is 100 Hz. Back off SYN waits (1/2/4 seconds) and retain a TSC
// fallback for shells that temporarily mask interrupts.
static int fsynExpired(U attempt)
{
#ifndef HOST_TEST
    return TimerTicks - startTick >= (100ULL << attempt) ||
           __rdtsc() - startCycles > (4000000000ULL << attempt);
#else
    (void)attempt;
    return expired();
#endif
}

// A SYN retransmission retains the same tuple and initial sequence number.
// A new connect attempt gets a different tuple, as with HTTPSGET reconnect.
static int fopenSocket(FSocket *s, U port)
{
    if (fcanceled)
        return 0;
    zero((B *)s, sizeof *s);
    s->port = port;
    s->sport = 49152 + (++serial & 16383);
    s->seq = (++serial * 2654435761u) ^ fip;
#ifndef HOST_TEST
    s->seq ^= (U)__rdtsc();
#endif
    s->open = 1;
    if (netDebug)
        streamStat(flog, "FTP TCP local port ", s->sport);
    for (U i = 0; i < FTP_SYN_TRIES && !s->failed; i++) {
        if (netDebug)
            streamStat(flog, "FTP SYN attempt ", i + 1);
        /* Keep polling even if the NIC reports a TX timeout. */
        if (!fsend(s, SYN, 0, 0)) {
            s->txBusy++;
            fsay("FTP SYN TX pending / timeout");
        }
        start();
        while (!fsynExpired(i) && !s->failed) {
            fpoll();
            if (s->established) {
                if (s->ackPending)
                    s->ackPending = !fsend(s, ACK, 0, 0);
                fsay(s->ackPending ? "FTP SYN-ACK OK / ACK TX pending"
                                   : "FTP SYN-ACK OK / ACK sent");
                if (s->txBusy)
                    streamStat(flog, "FTP TX timeouts ", s->txBusy);
                return 1;
            }
        }
    }
    s->open = 0;
    streamStat(flog, "FTP RX frames ", s->rxFrames);
    streamStat(flog, "FTP RX matching TCP ", s->rxMatch);
    streamStat(flog, "FTP RX rejected TCP ", s->rxRejected);
    streamStat(flog, "FTP SYN-ACK seen ", s->synAcks);
    streamStat(flog, "FTP unexpected TCP ", s->badHandshake);
    streamStat(flog, "FTP TX timeouts ", s->txBusy);
    fsay(s->failed ? "FAIL FTP TCP reset (RST)" : "FAIL FTP TCP SYN timeout");
    return 0;
}

static int farp(void)
{
    if (netDebug)
        fsay("FTP ARP resolving");
    if (!resolveArp(flink, fip)) {
        fsay("FAIL FTP ARP timeout / no route");
        return 0;
    }
    if (netDebug)
        fsay("FTP ARP ready");
    return 1;
}

static int fconnectSocket(FSocket *s, U port, int control)
{
    for (U i = 0; i < FTP_CONNECT_TRIES; i++) {
        if (i) {
            fsay("FTP TCP auto reconnect 1/1");
        }
        // Refresh ARP before the first control connection and every new tuple.
        if ((control || i) && !farp())
            continue;
        if (netDebug)
            streamStat(flog, control ? "FTP control port " : "FTP passive port ", port);
        if (fopenSocket(s, port)) {
            if (i)
                fsay("FTP TCP reconnect success");
            return 1;
        }
        if (s->failed)
            return 0; // Explicit server rejection is not a timeout.
    }
    return 0;
}

static int ftx(FSocket *s, U flags, const B *data, U n)
{
    U original = s->seq, goal = original + n + ((flags & FIN) ? 1u : 0u);
    for (int i = 0; i < ((s == &fc && (flags & FIN)) ? 1 : 4) && !s->failed; i++) {
        s->seq = original;
        (void)fsend(s, flags | ACK, data, n);
        s->seq = goal;
        start();
        while (!((s == &fc && (flags & FIN)) ? closeExpired() : expired()) && !s->failed) {
            fpoll();
            if (s->acked == goal)
                return 1;
        }
    }
    return 0;
}

static int fwriteSocket(FSocket *s, const B *p, U n)
{
    while (n) {
        if (!s->window) {
            start();
            while (!expired() && !s->window && !s->failed)
                fpoll();
        }
        if (!s->window || s->failed || s->fin)
            return 0;
        U k = n > 1200 ? 1200 : n;
        if (k > s->window)
            k = s->window;
        if (!ftx(s, PSH, p, k))
            return 0;
        if (s == &fd && pulse) {
            fbytes += k;
            if (!fstep())
                return 0;
        }
        n -= k;
        p += k;
    }
    return 1;
}

static int freadSocket(FSocket *s, B *out, U cap)
{
    start();
    while (s->pos == s->end && !s->fin && !s->failed && !expired())
        fpoll();
    if (s->failed)
        return -1;
    U n = s->end - s->pos;
    if (!n)
        return s->fin ? 0 : -1;
    if (n > cap)
        n = cap;
    copy(out, s->buf + s->pos, n);
    s->pos += n;
    (void)fsend(s, ACK, 0, 0);
    return (int)n;
}

static void freset(FSocket *s)
{
    if (s->open && s->established && !(s->closing && s->fin))
        (void)fsend(s, RST | ACK, 0, 0);
    s->open = 0;
}

static int ffinish(FSocket *s)
{
    if (s->failed || !s->established)
        return 0;
    if (!ftx(s, FIN, 0, 0))
        return 0;
    s->closing = 1;
    return 1;
}

static unsigned flen(const char *s)
{
    unsigned n = 0;
    while (s[n])
        n++;
    return n;
}

static int fcopy(char *d, unsigned cap, const char *s)
{
    unsigned n = flen(s);
    if (n >= cap)
        return 0;
    for (unsigned i = 0; i <= n; i++)
        d[i] = s[i];
    return 1;
}

static int feq(const char *a, const char *b)
{
    while (*a && *b) {
        char x = *a++, y = *b++;
        if (x >= 'a' && x <= 'z')
            x -= 32;
        if (y >= 'a' && y <= 'z')
            y -= 32;
        if (x != y)
            return 0;
    }
    return !*a && !*b;
}

static int fvalid(const char *s, unsigned cap)
{
    unsigned n = 0;
    while (*s) {
        if ((unsigned char)*s < 32 || *s == 127 || ++n >= cap)
            return 0;
        s++;
    }
    return 1;
}

static struct {
    char host[254], user[128], pass[128], cwd[1024];
    unsigned port;
    U address;
    int logged, pending;
} ftp;

static FtpItem fitems[FTP_MAX_ITEMS];
static int fcount, fmore;
static U frevision;
static char freply[2048], farg1[1024], farg2[1024];
static int foperation, lastReply, dataRejected, refreshAfter, refreshFailed;
static B ftransfer[4096];

static void fscrub(char *p, U n)
{
    volatile char *v = p;
    while (n--)
        *v++ = 0;
}

static int fline(FSocket *s, char *out, U cap)
{
    U n = 0, scanned = 0;
    int over = 0;
    while (scanned < 8192) {
        start();
        while (s->pos == s->end && !s->fin && !s->failed && !expired())
            fpoll();
        if (s->failed)
            return -1;
        if (s->pos == s->end)
            return s->fin && !n && !over ? 0 : -1;
        U old = s->pos;
        int end = 0;
        while (s->pos < s->end && scanned++ < 8192) {
            B c = s->buf[s->pos++];
            if (c == '\n') {
                end = 1;
                break;
            }
            if (c == '\r')
                continue;
            if (c < 32 && c != '\t')
                return -1;
            if (n + 1 < cap)
                out[n++] = (char)c;
            else
                over = 1;
        }
        if (s->pos != old)
            (void)fsend(s, ACK, 0, 0);
        if (end) {
            out[n] = 0;
            return over ? -1 : 1;
        }
    }
    return -1;
}

static int fcode(const char *p)
{
    if (flen(p) < 3 || p[0] < '1' || p[0] > '5' || p[1] < '0' || p[1] > '9' || p[2] < '0' ||
        p[2] > '9')
        return 0;
    return (p[0] - '0') * 100 + (p[1] - '0') * 10 + p[2] - '0';
}

static int freceive(void)
{
    lastReply = 0;
    if (fline(&fc, freply, sizeof freply) != 1)
        return 0;
    int code = fcode(freply);
    if (!code)
        return 0;
    if (freply[3] == ' ') {
        lastReply = code;
        return code;
    }
    if (freply[3] != '-')
        return 0;
    for (int i = 0; i < 128; i++) {
        if (fline(&fc, freply, sizeof freply) != 1)
            return 0;
        if (fcode(freply) == code && freply[3] == ' ') {
            lastReply = code;
            return code;
        }
    }
    return 0;
}

static int fcmd(const char *verb, const char *arg)
{
    lastReply = 0;
    char cmd[1100];
    U n = 0;
    while (*verb)
        cmd[n++] = *verb++;
    if (arg && *arg) {
        if (!fvalid(arg, 1024))
            return 0;
        cmd[n++] = ' ';
        while (*arg)
            cmd[n++] = *arg++;
    } else if (arg)
        cmd[n++] = ' ';
    cmd[n++] = '\r';
    cmd[n++] = '\n';
    int ok = fwriteSocket(&fc, (const B *)cmd, n);
    fscrub(cmd, sizeof cmd);
    return ok ? freceive() : 0;
}

static int fpwd(void)
{
    if (fcmd("PWD", 0) != 257)
        return 0;
    const char *p = freply + 4;
    while (*p && *p != '"')
        p++;
    if (*p++ != '"')
        return 0;
    char path[1024];
    U n = 0;
    while (*p) {
        if (*p == '"') {
            p++;
            if (*p != '"') {
                path[n] = 0;
                if (path[0] != '/')
                    return 0;
                return fcopy(ftp.cwd, sizeof ftp.cwd, path);
            }
        }
        if (n + 1 >= sizeof path)
            return 0;
        path[n++] = *p++;
    }
    return 0;
}

static unsigned fnum(const char **p, unsigned limit)
{
    unsigned n = 0;
    const char *s = *p;
    if (*s < '0' || *s > '9')
        return limit + 1;
    while (*s >= '0' && *s <= '9') {
        unsigned d = (unsigned)(*s++ - '0');
        if (n > limit / 10 || (n == limit / 10 && d > limit % 10))
            return limit + 1;
        n = n * 10 + d;
    }
    *p = s;
    return n;
}

static unsigned fpassive(void)
{
    int code = fcmd("EPSV", 0);
    const char *p = freply;
    if (code == 229) {
        while (*p && *p != '(')
            p++;
        if (*p++ != '(' || !p[0] || p[1] != p[0] || p[2] != p[0])
            return 0;
        char delim = *p;
        p += 3;
        unsigned port = fnum(&p, 65535);
        return *p == delim && p[1] == ')' && port <= 65535 ? port : 0;
    }
    if (code < 400)
        return 0;
    if (fcmd("PASV", 0) != 227)
        return 0;
    p = freply;
    while (*p && *p != '(')
        p++;
    if (*p++ != '(')
        return 0;
    unsigned v[6];
    for (int i = 0; i < 6; i++) {
        v[i] = fnum(&p, 255);
        if (v[i] > 255 || *p++ != (i == 5 ? ')' : ','))
            return 0;
    }
    // Never connect to an address supplied by PASV; pin to the control peer.
    return v[4] * 256 + v[5];
}

static int fdata(const char *cmd, const char *arg)
{
    dataRejected = 0;
    unsigned port = fpassive();
    if (!port) {
        fsay("FAIL FTP passive port / EPSV PASV");
        return 0;
    }
    if (!fconnectSocket(&fd, port, 0))
        return 0;
    int r = fcmd(cmd, arg);
    if (r == 125 || r == 150)
        return 1;
    dataRejected = r >= 400;
    freset(&fd);
    return 0;
}

static int fcomplete(int sending)
{
    if (!ffinish(&fd))
        return 0;
    if (sending) {
        start();
        while (!fd.fin && !fd.failed && !expired())
            fpoll();
        if (!fd.fin || fd.failed)
            return 0;
    }
    int r = freceive();
    fd.open = 0;
    return r == 226 || r == 250;
}

static int fnameok(const char *name)
{
    if (!*name || feq(name, ".") || feq(name, "..") || !fvalid(name, 256))
        return 0;
    while (*name)
        if (*name++ == '/')
            return 0;
    return 1;
}

static int fadd(const char *name, int folder, unsigned size)
{
    if (!fnameok(name))
        return 1;
    if (fcount >= FTP_MAX_ITEMS) {
        fmore = 1;
        return 1;
    }
    FtpItem *a = fitems + fcount++;
    fcopy(a->name, sizeof a->name, name);
    a->folder = folder;
    a->size = size;
    return 1;
}

static void fmlsd(char *line)
{
    char *p = line;
    int type = -1;
    unsigned size = 0;
    while (*p && *p != ' ') {
        char *fact = p;
        while (*p && *p != ';' && *p != ' ')
            p++;
        if (*p != ';')
            return;
        *p++ = 0;
        if (feq(fact, "type=file"))
            type = 0;
        else if (feq(fact, "type=dir"))
            type = 1;
        else if ((fact[0] == 's' || fact[0] == 'S') && (fact[1] == 'i' || fact[1] == 'I') &&
                 (fact[2] == 'z' || fact[2] == 'Z') && (fact[3] == 'e' || fact[3] == 'E') &&
                 fact[4] == '=') {
            const char *digits = fact + 5;
            unsigned long long x = 0;
            while (*digits >= '0' && *digits <= '9' && x <= 0xffffffffULL)
                x = x * 10 + (unsigned)(*digits++ - '0');
            size = x > 0xffffffffULL ? 0xffffffffu : (unsigned)x;
        }
    }
    if (*p == ' ' && type >= 0)
        fadd(p + 1, type, size);
}

// Traditional UNIX LIST fallback, skips symlinks and unknown formats.
static void flistLine(char *line)
{
    if (line[0] != '-' && line[0] != 'd')
        return;
    char *p = line;
    unsigned size = 0;
    for (int field = 0; field < 8; field++) {
        while (*p == ' ')
            p++;
        if (!*p)
            return;
        if (field == 4) {
            const char *digits = p;
            unsigned long long x = 0;
            while (*digits >= '0' && *digits <= '9' && x <= 0xffffffffULL)
                x = x * 10 + (unsigned)(*digits++ - '0');
            size = x > 0xffffffffULL ? 0xffffffffu : (unsigned)x;
        }
        while (*p && *p != ' ')
            p++;
    }
    while (*p == ' ')
        p++;
    fadd(p, line[0] == 'd', size);
}

static int flist(void)
{
    fcount = fmore = 0;
    int machine = fdata("MLSD", 0);
    if (!machine) {
        if (!dataRejected || !fdata("LIST", 0))
            return 0;
    }
    char line[2048];
    int r;
    while ((r = fline(&fd, line, sizeof line)) > 0) {
        if (machine)
            fmlsd(line);
        else
            flistLine(line);
    }
    if (r < 0 || !fcomplete(0)) {
        fcount = fmore = 0;
        return 0;
    }
    if (!machine)
        fsay("FTP LIST fallback (UNIX entries only)");
    if (fmore)
        fsay("FTP listing limited to 256 entries");
    return 1;
}

static int fdownload(void)
{
    const char *err = FatDownloadBegin(farg2);
    if (err) {
        fsay(err);
        return 0;
    }
    int ok = 0, known = 0;
    U expected = 0, received = 0;
    int code = fcmd("SIZE", farg1);
    if (code == 213) {
        const char *p = freply + 4;
        unsigned long long n = 0;
        if (*p < '0' || *p > '9')
            goto done;
        while (*p >= '0' && *p <= '9') {
            n = n * 10 + (unsigned)(*p++ - '0');
            if (n > 0xffffffffULL) {
                fsay("FAIL FTP file exceeds FAT32 size");
                goto done;
            }
        }
        if (*p)
            goto done;
        known = 1;
        expected = (U)n;
        fknown = 1;
        ftotal = expected;
    } else if (code < 400)
        goto done;
    if (fdata("RETR", farg1)) {
        int n;
        while ((n = freadSocket(&fd, ftransfer, sizeof ftransfer)) > 0) {
            if ((U)n > 0xffffffffu - received || (known && (U)n > expected - received) ||
                !FatDownloadWrite(ftransfer, (U)n))
                break;
            received += (U)n;
            fbytes = received;
            if (!fstep())
                break;
        }
        if (!fcanceled && n == 0 && fcomplete(0) && (!known || received == expected) &&
            FatDownloadFinish())
            ok = 1;
        else if (known && received != expected)
            fsay("FAIL FTP download size mismatch");
    }
done:
    if (!ok && !FatDownloadAbort())
        fsay("FAIL FAT32 cleanup - run CHKDSK");
    return ok;
}

static int fupload(void)
{
    unsigned size;
    if (!FatUploadBegin(farg1, &size)) {
        fsay("FAIL local file open");
        return 0;
    }
    unsigned sent = 0;
    int ok = 0;
    ftotal = size;
    fknown = 1;
    if (fdata("STOR", farg2)) {
        int n;
        while ((n = FatUploadRead(ftransfer, sizeof ftransfer)) > 0) {
            if (!fwriteSocket(&fd, ftransfer, (U)n))
                break;
            sent += (U)n;
        }
        if (n == 0 && sent == size && fcomplete(1))
            ok = 1;
    }
    FatUploadClose();
    if (!ok)
        fsay("FAIL upload - server may contain partial file");
    return ok;
}

static int fsession(NetLink *link, NetworkLog log)
{
    flink = link;
    fc.open = fd.open = 0;
    flog = log;
#ifndef HOST_TEST
    // Avoid repeatedly using the same local ports after reboot.
    if (!fseeded) {
        serial ^= (U)__rdtsc();
        fseeded = 1;
    }
#endif
    if (netDebug)
        fsay("FTP 32-2 connection diagnostics");
    if (netDebug)
        show(log, "FTP local IP ", cfg.ip);
    if (netDebug)
        show(log, "FTP server IP ", fip);
    if (netDebug)
        show(log, "FTP next hop ", route(cfg, fip));
    if (!fconnectSocket(&fc, ftp.port, 1))
        return 0;
    int r = freceive(), ok = 0;
    if (r == 120)
        r = freceive();
    if (!r) {
        // No credentials or file commands have been sent: safe to reconnect.
        fsay("FTP greeting timeout / reconnect 1/1");
        freset(&fc);
        if (!fconnectSocket(&fc, ftp.port, 1))
            return 0;
        r = freceive();
        if (r == 120)
            r = freceive();
    }
    if (netDebug)
        streamStat(log, "FTP greeting reply ", (U)r);
    if (r != 220) {
        fsay("FAIL FTP greeting");
        goto done;
    }
    r = fcmd("USER", ftp.user);
    if (netDebug)
        streamStat(log, "FTP USER reply ", (U)r);
    if (r == 331) {
        r = fcmd("PASS", ftp.pass);
        if (netDebug)
            streamStat(log, "FTP PASS reply ", (U)r);
    }
    if (r != 230) {
        fsay("FAIL FTP login");
        goto done;
    }
    if (fcmd("TYPE", "I") != 200) {
        fsay("FAIL FTP binary mode");
        goto done;
    }
    if (netDebug)
        fsay("FTP login / binary mode OK");
    if (foperation == -1) {
        ok = fpwd();
        goto done;
    }
    if (fcmd("CWD", ftp.cwd) != 250) {
        fsay("FAIL FTP restore directory");
        goto done;
    }
    switch (foperation) {
        case FTP_LIST:
            ok = flist();
            break;
        case FTP_CD:
            ok = fcmd("CWD", farg1) == 250 && fpwd();
            if (ok)
                fcount = fmore = 0;
            break;
        case FTP_GET:
            ok = fdownload();
            break;
        case FTP_PUT:
            ok = fupload();
            break;
        case FTP_MKDIR:
            ok = fcmd("MKD", farg1) == 257;
            break;
        case FTP_DELETE:
            ok = fcmd("DELE", farg1) == 250;
            break;
        case FTP_RMDIR:
            ok = fcmd("RMD", farg1) == 250;
            break;
        case FTP_RENAME:
            ok = fcmd("RNFR", farg1) == 350 && fcmd("RNTO", farg2) == 250;
            break;
    }
done:
    freset(&fd);
    if (ok && refreshAfter && foperation != FTP_LIST) {
        refreshFailed = !flist();
        freset(&fd);
    }
    if (ok && !fc.failed) {
        (void)fcmd("QUIT", 0);
        if (ffinish(&fc)) {
            start();
            while (!fc.fin && !fc.failed && !closeExpired())
                fpoll();
        }
    }
    freset(&fc);
    fscrub((char *)local.frame, sizeof local.frame);
    return ok;
}

static int fexecute(int op, NetworkLog log)
{
    if (!cfg.ip) {
        log("FAIL configure IP / DHCP first");
        return 0;
    }
    if (op == -1)
        ftp.address = resolve(ftp.host, log);
    fip = ftp.address;
    if (!fip) {
        log("FAIL FTP DNS");
        return 0;
    }
    if (!unicast(fip) || fip == cfg.ip || (route(cfg, fip) == fip && !station(cfg, fip))) {
        log("FAIL FTP server IP");
        return 0;
    }
    refreshFailed = 0;
    foperation = op;
    lastReply = 0;
    int ok = NetworkSession(fsession, log);
    if (ok)
        log(refreshFailed ? "FTP OK / list failed - Refresh" : "FTP OK");
    else if (lastReply >= 400) {
        char msg[] = "FAIL FTP reply 000";
        msg[15] = (char)('0' + lastReply / 100);
        msg[16] = (char)('0' + lastReply / 10 % 10);
        msg[17] = (char)('0' + lastReply % 10);
        log(msg);
    } else
        log("FAIL FTP operation");
    return ok;
}

void FtpLogout(void)
{
    fscrub((char *)&ftp, sizeof ftp);
    fcount = fmore = 0;
    frevision++;
}

int FtpLogin(const char *host, unsigned port, const char *user, const char *password,
             NetworkLog log)
{
    // Inputs can refer to current pending login state, so stage before clearing.
    char h[254], u[128], p[128];
    if (!port || port > 65535 || !*host || !*user || !fvalid(host, sizeof h) ||
        !fvalid(user, sizeof u) || !fvalid(password, sizeof p)) {
        log("FAIL FTP login fields");
        return 0;
    }
    fcopy(h, sizeof h, host);
    fcopy(u, sizeof u, user);
    fcopy(p, sizeof p, password);
    FtpLogout();
    fcopy(ftp.host, sizeof ftp.host, h);
    fcopy(ftp.user, sizeof ftp.user, u);
    fcopy(ftp.pass, sizeof ftp.pass, p);
    fscrub(p, sizeof p);
    ftp.port = port;
    log("FTP plaintext - trusted network only");
    if (!fexecute(-1, log)) {
        FtpLogout();
        return 0;
    }
    ftp.logged = 1;
    return 1;
}

int FtpLoginList(const char *h, unsigned port, const char *u, const char *p, NetworkLog log)
{
    refreshAfter = 1;
    int ok = FtpLogin(h, port, u, p, log);
    refreshAfter = 0;
    return ok;
}

int FtpRunList(int op, const char *a, const char *b, NetworkLog log)
{
    refreshAfter = 1;
    int ok = FtpRun(op, a, b, log);
    refreshAfter = 0;
    return ok;
}

int FtpConnected(void)
{
    return ftp.logged;
}

unsigned FtpRevision(void)
{
    return frevision;
}

const char *FtpPath(void)
{
    return ftp.cwd;
}

const char *FtpHost(void)
{
    return ftp.host;
}

const FtpItem *FtpItems(int *count, int *more)
{
    *count = fcount;
    *more = fmore;
    return fitems;
}

int FtpRun(int op, const char *a, const char *b, NetworkLog log)
{
    if (!ftp.logged) {
        log("FAIL FTP not logged in");
        return 0;
    }
    if (!a)
        a = "";
    if (!b)
        b = "";
    if (!fvalid(a, sizeof farg1) || !fvalid(b, sizeof farg2) || (op != FTP_LIST && !*a) ||
        ((op == FTP_GET || op == FTP_PUT || op == FTP_RENAME) && !*b)) {
        log("FAIL FTP invalid argument");
        return 0;
    }
    fcopy(farg1, sizeof farg1, a);
    fcopy(farg2, sizeof farg2, b);
    int ok = fexecute(op, log);
    if (op == FTP_LIST || op == FTP_CD || op == FTP_PUT || op == FTP_MKDIR || op == FTP_DELETE ||
        op == FTP_RMDIR || op == FTP_RENAME)
        frevision++;
    return ok;
}

int FtpPasswordPending(void)
{
    return ftp.pending;
}

void FtpCancelPassword(void)
{
    if (ftp.pending)
        FtpLogout();
}

int FtpPassword(const char *password, NetworkLog log)
{
    if (!ftp.pending)
        return 0;
    int ok = FtpLogin(ftp.host, ftp.port, ftp.user, password, log);
    if (!ok)
        FtpLogout();
    return ok;
}

static int fword(const char **line, char *out, U cap)
{
    const char *p = *line;
    while (*p == ' ')
        p++;
    int quote = *p == '"';
    if (quote)
        p++;
    U n = 0;
    while (*p && (quote ? *p != '"' : *p != ' ')) {
        if (n + 1 >= cap)
            return 0;
        out[n++] = *p++;
    }
    if (quote) {
        if (*p++ != '"' || (*p && *p != ' '))
            return 0;
    }
    while (*p == ' ')
        p++;
    *line = p;
    out[n] = 0;
    return 1;
}

static char *fdecimal(char *dst, U value)
{
    char rev[10];
    int n = 0;
    do {
        rev[n++] = (char)('0' + value % 10);
        value /= 10;
    } while (value);
    while (n)
        *dst++ = rev[--n];
    *dst = 0;
    return dst;
}

static const char *fbase(const char *p)
{
    const char *b = p;
    while (*p) {
        if (*p == '/')
            b = p + 1;
        p++;
    }
    return b;
}

static NetworkLog progressLog;
static U nextMark;

static int textPulse(U bytes, U total, int known)
{
    if (known && total) {
        unsigned percent = (unsigned)((unsigned long long)bytes * 100 / total);
        if (percent >= nextMark && percent < 100) {
            char line[48];
            char *p = fdecimal(line, percent);
            *p++ = '%';
            *p++ = ' ';
            p = fdecimal(p, bytes);
            *p++ = '/';
            p = fdecimal(p, total);
            *p = 0;
            progressLog(line);
            nextMark = (percent / 20 + 1) * 20;
        }
    } else if (!known && bytes / 1048576 >= nextMark) {
        char line[32];
        char *p = fdecimal(line, bytes);
        *p++ = ' ';
        *p++ = 'B';
        *p = 0;
        progressLog(line);
        nextMark = bytes / 1048576 + 1;
    }
    return 0;
}

int FtpCommand(const char *line, NetworkLog log)
{
    char cmd[32], a[1024], b[1024], c[32];
    if (!fword(&line, cmd, sizeof cmd))
        return 0;
    if (feq(cmd, "FTPHELP")) {
        log("FTP - open graphical FTP client");
        log("FTPLOGIN host user [port] - hidden password prompt");
        log("FTPLS FTPPWD FTPCD directory FTPLOGOUT");
        log("FTPGET remote [local] / FTPPUT local [remote]");
        log("FTPMKDIR FTPDEL FTPRMDIR FTPREN old new");
        log("FTPGET create-only; FTPPUT may overwrite server file.");
        log("FTP plaintext; passive IPv4; quote paths with spaces.");
        return 1;
    }
    if (feq(cmd, "FTPLOGOUT")) {
        FtpLogout();
        log("FTP logged out");
        return 1;
    }
    if (feq(cmd, "FTPPWD")) {
        log(ftp.logged ? ftp.cwd : "FAIL FTP not logged in");
        return 1;
    }
    int op = -2;
    if (feq(cmd, "FTPLOGIN"))
        op = -1;
    else if (feq(cmd, "FTPLS"))
        op = FTP_LIST;
    else if (feq(cmd, "FTPCD"))
        op = FTP_CD;
    else if (feq(cmd, "FTPGET"))
        op = FTP_GET;
    else if (feq(cmd, "FTPPUT"))
        op = FTP_PUT;
    else if (feq(cmd, "FTPMKDIR"))
        op = FTP_MKDIR;
    else if (feq(cmd, "FTPDEL"))
        op = FTP_DELETE;
    else if (feq(cmd, "FTPRMDIR"))
        op = FTP_RMDIR;
    else if (feq(cmd, "FTPREN"))
        op = FTP_RENAME;
    if (op == -2)
        return 0;
    if (!fword(&line, a, sizeof a) || !fword(&line, b, sizeof b) || !fword(&line, c, sizeof c) ||
        *line) {
        log("FAIL FTP syntax");
        return 1;
    }
    if (op == -1) {
        unsigned port = 21;
        const char *p = c;
        if (*c) {
            port = fnum(&p, 65535);
            if (*p || !port || port > 65535)
                goto syntax;
        }
        if (!*a || !*b || !fvalid(a, sizeof ftp.host) || !fvalid(b, sizeof ftp.user))
            goto syntax;
        FtpLogout();
        fcopy(ftp.host, sizeof ftp.host, a);
        fcopy(ftp.user, sizeof ftp.user, b);
        ftp.port = port;
        ftp.pending = 1;
        log("FTP password (hidden):");
        return 2;
    }
    if (*c || (op == FTP_LIST && (*a || *b)) || (op != FTP_LIST && !*a))
        goto syntax;
    if ((op == FTP_GET || op == FTP_PUT) && !*b)
        fcopy(b, sizeof b, fbase(a));
    if (op != FTP_GET && op != FTP_PUT && op != FTP_RENAME && *b)
        goto syntax;
    if (op == FTP_PUT)
        log("FTP STOR may overwrite the server file");
    if (op == FTP_GET || op == FTP_PUT) {
        progressLog = log;
        nextMark = 1;
        FtpSetPulse(textPulse);
        int success = FtpRun(op, a, b, log);
        FtpSetPulse(0);
        progressLog = 0;
        if (success)
            log(op == FTP_GET ? "DOWNLOAD 100%" : "UPLOAD 100%");
        return 1;
    }
    if (FtpRun(op, a, b, log) && op == FTP_LIST) {
        for (int i = 0; i < fcount; i++) {
            char msg[280];
            msg[0] = fitems[i].folder ? 'D' : 'F';
            msg[1] = ' ';
            char *p = msg + 2;
            if (!fitems[i].folder) {
                p = fdecimal(p, fitems[i].size);
                *p++ = ' ';
            }
            fcopy(p, (U)(sizeof msg - (p - msg)), fitems[i].name);
            log(msg);
        }
    }
    return 1;
syntax:
    log("FAIL FTP syntax - FTPHELP");
    return 1;
}
