/* Blocking TCP stream for one foreground TLS session. */
#include <stddef.h>
#include "tls.h"
static char tlsName[254];

typedef struct {
    NetLink *link;
    U pos, end, fin, rxFin, rxTimeout, txFail, txBytes, rxBytes, retries, reset;
    B buf[8192];
} Stream;

static Stream stream;

static int emitTcp(Stream *c, U flags, const B *data, U size)
{
    U n = packet(&local, q.dst, TCP, q.src, q.port, q.seq, q.ack, flags, data, size);
    if (!n)
        return 0;
    /* Advertise only space actually available in the receive buffer. */
    B *ip = local.frame + 14, *tcp = ip + 20;
    U window = (U)sizeof c->buf - c->end;
    put16(tcp + 14, window);
    put16(tcp + 16, 0);
    U bytes = get16(ip + 2) - 20;
    put16(tcp + 16, sum(tcp, bytes, pseudo(ip, bytes)));
    return c->link->send(local.frame, n);
}

static int pump(Stream *c, U flags, const B *data, U size)
{
    U step = size + ((flags & (SYN | FIN)) ? 1u : 0u);
    for (U retry = 0; retry < ((flags & FIN) ? 1u : 4u); retry++) {
        if (retry)
            c->retries++;
        /* A DMA timeout does not prove the frame was never delivered. */
        (void)emitTcp(c, flags, data, size);
        start();
        while (
            !((flags & FIN) ? closeExpired() : ((flags & SYN) ? probeExpired(retry) : expired()))) {
            U n = c->link->receive(incoming), out;
            if (!n)
                continue;
            Segment s;
            int ok = parse(&local, incoming, n, &s, &out);
            if (out)
                (void)c->link->send(local.frame, out);
            if (!ok || s.proto != TCP || s.src != q.dst || s.sport != q.port || s.port != q.src)
                continue;
            if (s.flags & RST) {
                if (s.seq == q.ack || ((s.flags & ACK) && s.ack == q.seq + step)) {
                    c->reset = 1;
                    return 0;
                }
                continue;
            }
            if (!(s.flags & ACK))
                continue;
            if (flags & SYN) {
                if ((s.flags & (SYN | FIN)) != SYN || s.ack != q.seq + 1 || s.len)
                    continue;
                q.seq++;
                q.ack = s.seq + 1;
                (void)emitTcp(c, ACK, 0, 0);
                return 1;
            }
            if (s.flags & SYN) {
                /* Our final handshake ACK may have been lost. ACK duplicate SYN-ACK. */
                if (s.seq + 1 == q.ack && s.ack == q.seq)
                    (void)emitTcp(c, ACK, 0, 0);
                continue;
            }
            if (s.ack - q.seq > step)
                continue;
            int sent = step && s.ack == q.seq + step;
            if (sent)
                q.seq = s.ack;
            if (s.len || (s.flags & FIN)) {
                U skip = q.ack - s.seq;
                if (!c->fin && skip <= s.len && s.len - skip <= sizeof c->buf - c->end) {
                    U fresh = s.len - skip;
                    copy(c->buf + c->end, s.body + skip, fresh);
                    c->end += fresh;
                    q.ack += fresh;
                    c->rxBytes += fresh;
                    if (s.flags & FIN) {
                        c->fin = 1;
                        q.ack++;
                    }
                }
                (void)emitTcp(c, ACK, 0, 0);
            }
            if (sent || (!step && (c->end || c->fin)))
                return 1;
        }
    }
    return 0;
}

static int streamRead(void *ctx, B *dst, size_t len)
{
    Stream *c = ctx;
    if (c->pos == c->end) {
        c->pos = c->end = 0;
        if (c->fin) {
            c->rxFin = 1;
            return -1;
        }
        if (!pump(c, ACK, 0, 0)) {
            c->rxTimeout = 1;
            return -1;
        }
        if (!c->end) {
            if (c->fin)
                c->rxFin = 1;
            else
                c->rxTimeout = 1;
            return -1;
        }
    }
    U n = c->end - c->pos;
    if (n > len)
        n = (U)len;
    copy(dst, c->buf + c->pos, n);
    c->pos += n;
    return (int)n;
}

static int streamWrite(void *ctx, const B *src, size_t len)
{
    Stream *c = ctx;
    if (c->pos) {
        U remain = c->end - c->pos;
        copy(c->buf, c->buf + c->pos, remain);
        c->pos = 0;
        c->end = remain;
    }
    U n = len > 512 ? 512 : (U)len;
    if (!pump(ctx, PSH | ACK, src, n)) {
        ((Stream *)ctx)->txFail = 1;
        return -1;
    }
    ((Stream *)ctx)->txBytes += n;
    return (int)n;
}

static void streamStat(NetworkLog log, const char *label, U value)
{
    char msg[48];
    U i = 0, j = 0;
    char digits[10];
    while (*label && i < 35)
        msg[i++] = *label++;
    do {
        digits[j++] = (char)('0' + value % 10);
        value /= 10;
    } while (value);
    while (j)
        msg[i++] = digits[--j];
    msg[i] = 0;
    log(msg);
}

static int retryable;
static int requestSave;

static int connectStream(NetLink *l, NetworkLog log, int secure)
{
    Stream *c = &stream;
    zero((B *)c, sizeof *c);
    c->link = l;
    httpReset(requestSave);
    retryable = 1;
    if (netDebug)
        log(secure ? "HTTPS RX BUFFER RESET" : "HTTP RX BUFFER RESET");
    if (!resolveArp(l, q.dst)) {
        log("HTTP ARP FAILED");
        return 0;
    }
    if (netDebug)
        log(secure ? "HTTPS ARP READY" : "HTTP ARP READY");
    q.src = 49152 + ((serial += 65539) & 16383);
    q.seq = serial;
    q.ack = 0;
#ifndef HOST_TEST
    q.seq ^= (U)__rdtsc();
#endif
    if (!pump(c, SYN, 0, 0)) {
        log("HTTP TCP CONNECT FAILED");
        return 0;
    }
    if (netDebug)
        log(secure ? "TCP 443 CONNECTED" : "TCP 80 CONNECTED");
    return 1;
}

static int secureAttempt(NetLink *l, NetworkLog log)
{
    Stream *c = &stream;
    if (!connectStream(l, log, 1))
        return 0;
    if (netDebug)
        log("TLS CLIENT HANDSHAKE START");
    int ok = TlsGet(tlsName, q.data, q.len, streamRead, streamWrite, c, httpOutput, log);
    if (ok)
        ok = httpEnd(log, 1);
    if (!ok) {
        retryable = !response.raw && (c->rxTimeout || c->txFail || c->reset);
        if (response.raw)
            httpEnd(log, 0);
        httpPreviewFlush(log);
        streamStat(log, "TLS TCP TX ACKED ", c->txBytes);
        streamStat(log, "TLS TCP RX BYTES ", c->rxBytes);
        streamStat(log, "TCP RETRIES ", c->retries);
        if (c->rxFin)
            log("HTTPS TCP FIN BEFORE COMPLETE RESPONSE");
        else if (c->rxTimeout)
            log("HTTPS TCP RECEIVE TIMEOUT");
        if (c->txFail)
            log("HTTPS TCP SEND / ACK FAILED");
        emitTcp(c, RST | ACK, 0, 0);
        return 0;
    }
    retryable = 0;
    // Framed HTTP success does not depend on a separate TCP FIN arriving.
    // Close the one-shot connection; do not replay a completed GET.
    (void)pump(c, FIN | ACK, 0, 0);
    if (!c->fin)
        (void)emitTcp(c, RST | ACK, 0, 0);
    return 1;
}

static int secureSession(NetLink *l, NetworkLog log)
{
    for (U attempt = 0; attempt < 2; attempt++) {
        if (secureAttempt(l, log)) {
            if (attempt)
                log("HTTPS RECONNECT SUCCESS");
            return 1;
        }
        if (!retryable || attempt)
            return 0;
        log("HTTPS AUTO RECONNECT 1/1");
    }
    return 0;
}

static int plainSession(NetLink *l, NetworkLog log)
{
    Stream *c = &stream;
    B bytes[1024];
    if (!connectStream(l, log, 0))
        return 0;
    int ok = streamWrite(c, q.data, q.len) == (int)q.len;
    while (ok) {
        int n = streamRead(c, bytes, sizeof bytes);
        if (n <= 0) {
            ok = httpEnd(log, c->rxFin != 0);
            break;
        }
        int r = httpOutput(log, bytes, (U)n);
        if (r) {
            ok = r > 0;
            break;
        }
    }
    if (ok) {
        (void)pump(c, FIN | ACK, 0, 0);
        if (!c->fin)
            (void)emitTcp(c, RST | ACK, 0, 0);
    } else {
        httpEnd(log, 0);
        (void)emitTcp(c, RST | ACK, 0, 0);
    }
    return ok;
}

// Strict URL parser, no credentials/ports, same original 512-byte request bound.
static char target[HTTP_LOCATION], nextTarget[HTTP_LOCATION], outputPath[1024],
    urlPath[HTTP_LOCATION];

static int appendUrl(char *dst, U *n, const char *s)
{
    while (*s) {
        if (*n + 1 >= HTTP_LOCATION)
            return 0;
        dst[(*n)++] = *s++;
    }
    dst[*n] = 0;
    return 1;
}

static void normalizePath(void)
{
    U read = 0, write = 0;
    while (urlPath[read] && urlPath[read] != '?') {
        U startAt = read++; // path starts with '/'
        while (urlPath[read] && urlPath[read] != '/' && urlPath[read] != '?')
            read++;
        U len = read - startAt;
        int dot = len == 2 && urlPath[startAt + 1] == '.';
        int parent = len == 3 && urlPath[startAt + 1] == '.' && urlPath[startAt + 2] == '.';
        if (parent) {
            while (write && urlPath[write - 1] != '/')
                write--;
            if (write)
                write--;
        }
        if (dot || parent) {
            if (urlPath[read] != '/')
                urlPath[write++] = '/';
        } else
            for (U i = startAt; i < read; i++)
                urlPath[write++] = urlPath[i];
    }
    if (!write)
        urlPath[write++] = '/';
    while (urlPath[read])
        urlPath[write++] = urlPath[read++];
    urlPath[write] = 0;
}

static int parseUrl(const char *url, int defaultSecure, int *secure)
{
    *secure = defaultSecure;
    U n = 0, label = 0, letters = 0;
    if (httpPrefix(url, "https://")) {
        *secure = 1;
        url += 8;
    } else if (httpPrefix(url, "http://")) {
        *secure = 0;
        url += 7;
    }
    while (*url && *url != '/' && *url != '?') {
        char ch = *url++;
        if (ch >= 'A' && ch <= 'Z')
            ch += 32;
        if (n >= 253)
            return 0;
        if (ch == '.') {
            if (!label || tlsName[n - 1] == '-')
                return 0;
            label = 0;
        } else {
            if (ch >= 'a' && ch <= 'z')
                letters++;
            else if (!(ch >= '0' && ch <= '9') && !(ch == '-' && label))
                return 0;
            if (++label > 63)
                return 0;
        }
        tlsName[n++] = ch;
    }
    if (!n || !label || tlsName[n - 1] == '-' || (*secure && !letters))
        return 0;
    tlsName[n] = 0;
    n = 0;
    if (*url != '/')
        urlPath[n++] = '/';
    while (*url) {
        if ((B)*url <= 32 || (B)*url >= 127 || *url == '#' || *url == '\\' ||
            n + 1 >= sizeof urlPath)
            return 0;
        urlPath[n++] = *url++;
    }
    urlPath[n] = 0;
    normalizePath();
    return 1;
}

static int prepareGet(NetLink *link, NetworkLog log, int secure)
{
    const char *parts[] = {"GET ", urlPath, " HTTP/1.1\r\nHost: ", tlsName,
                           "\r\nConnection: close\r\nAccept-Encoding: identity\r\n\r\n"};
    q.len = 0;
    for (U i = 0; i < 5; i++)
        for (const char *p = parts[i]; *p; p++) {
            if (q.len >= 512) {
                log("HTTP REQUEST TOO LONG");
                return 0;
            }
            q.data[q.len++] = (B)*p;
        }
    q.dst = resolveOn(link, tlsName, log);
    if (!unicast(q.dst))
        return 0;
    q.port = secure ? 443 : 80;
    q.proto = TCP;
    return 1;
}

static int getSecure(NetLink *l, NetworkLog log)
{
    return prepareGet(l, log, 1) && secureSession(l, log);
}

static int getPlain(NetLink *l, NetworkLog log)
{
    return prepareGet(l, log, 0) && plainSession(l, log);
}

// Resolve absolute, scheme-relative, origin-relative, query-only, and
// directory-relative redirects. Strip fragments (not sent on the wire).
static int redirectUrl(int secure)
{
    char *loc = response.location;
    U n = 0;
    for (U i = 0; loc[i]; i++)
        if (loc[i] == '#') {
            loc[i] = 0;
            break;
        }
    if (!*loc)
        return 0;
    if (httpPrefix(loc, "https://") || httpPrefix(loc, "http://"))
        return appendUrl(nextTarget, &n, loc);
    if (!appendUrl(nextTarget, &n, secure ? "https:" : "http:"))
        return 0;
    if (loc[0] == '/' && loc[1] == '/')
        return appendUrl(nextTarget, &n, loc);
    if (!appendUrl(nextTarget, &n, "//") || !appendUrl(nextTarget, &n, tlsName))
        return 0;
    if (*loc == '/')
        return appendUrl(nextTarget, &n, loc);
    U end = 0, last = 0;
    while (urlPath[end] && urlPath[end] != '?') {
        if (urlPath[end] == '/')
            last = end + 1;
        end++;
    }
    U take = *loc == '?' ? end : last;
    for (U i = 0; i < take; i++) {
        if (n + 1 >= HTTP_LOCATION)
            return 0;
        nextTarget[n++] = urlPath[i];
    }
    nextTarget[n] = 0;
    return appendUrl(nextTarget, &n, loc);
}

static int getCommand(const char *args, NetworkLog log, int secure)
{
    U n = 0;
    int initial = secure;
    while (*args && *args != ' ') {
        if (n + 1 >= sizeof target)
            return 0;
        target[n++] = *args++;
    }
    target[n] = 0;
    if (!n)
        return 0;
    while (*args == ' ')
        args++;
    n = 0;
    if (*args) {
        int quoted = *args == '"';
        if (quoted)
            args++;
        while (*args && *args != (quoted ? '"' : ' ')) {
            if (n + 1 >= sizeof outputPath)
                return 0;
            outputPath[n++] = *args++;
        }
        if (quoted) {
            if (*args != '"')
                return 0;
            args++;
        }
        while (*args == ' ')
            args++;
        if (*args || !n)
            return 0;
    }
    outputPath[n] = 0;
    requestSave = n != 0;
    if (!parseUrl(target, secure, &secure) || secure != initial) {
        log("HTTP INVALID URL / SCHEME");
        return 0;
    }
    if (requestSave) {
        const char *err = FatDownloadBegin(outputPath);
        if (err) {
            log(err);
            return 0;
        }
    }
    int ok = 0;
    for (U hops = 0; hops <= 5; hops++) {
        httpReset(requestSave);
        if (!NetworkSession(secure ? getSecure : getPlain, log))
            break;
        if (response.state != HS_DONE) {
            log("HTTP INCOMPLETE RESPONSE");
            break;
        }
        if (!response.isRedirect) {
            ok = 1;
            break;
        }
        if (hops == 5) {
            log("HTTP REDIRECT LIMIT 5");
            break;
        }
        if (!redirectUrl(secure)) {
            log("HTTP INVALID REDIRECT");
            break;
        }
        int previous = secure;
        if (!parseUrl(nextTarget, secure, &secure)) {
            log("HTTP UNSUPPORTED REDIRECT URL");
            break;
        }
        if (previous && !secure) {
            log("HTTPS DOWNGRADE REFUSED");
            break;
        }
        log("HTTP FOLLOW REDIRECT");
        log(nextTarget);
    }
    httpPreviewFlush(log);
    if (ok) {
        if (requestSave) {
            if (!FatDownloadFinish()) {
                log("HTTP FILE COMMIT FAILED / CHECK DISK");
                ok = 0;
            } else {
                log("HTTP FILE SAVED");
                log(outputPath);
            }
        } else if (response.body > HTTP_PREVIEW)
            log("HTTP PREVIEW ONLY / USE OUTPUT FILE FOR FULL BODY");
        httpProgress(log);
        if (ok)
            log("HTTP RESPONSE COMPLETE");
    }
    if (!ok && requestSave && !FatDownloadAbort())
        log("HTTP FILE CLEANUP FAILED / RUN CHKDSK");
    requestSave = 0;
    return ok;
}

static int httpGet(const char *url, NetworkLog log)
{
    return getCommand(url, log, 0);
}

static int httpsGet(const char *url, NetworkLog log)
{
    return getCommand(url, log, 1);
}
