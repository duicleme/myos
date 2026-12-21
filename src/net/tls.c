#include <stddef.h>
#include <intrin.h>
#include "tls.h"
#include "bearssl.h"
#ifdef TLS_TEST
#include "testroots.h"
#else
#include "roots.h"
#endif
static br_ssl_client_context client;
static br_x509_minimal_context chain;
static unsigned char iobuf[BR_SSL_BUFSIZE_BIDI], plain[1024];
static unsigned long long epoch;
extern unsigned long long ReadTimerSeconds(void);

typedef struct {
    unsigned short year;
    unsigned char month, day, hour, min, sec, pad;
    unsigned nano;
    short zone;
    unsigned char dst, pad2;
} Clock;

typedef struct {
    unsigned char header[24];
    unsigned long long (*get)(Clock *, void *);
} Services;

static unsigned leap(unsigned y)
{
    return y % 4 == 0 && (y % 100 != 0 || y % 400 == 0);
}

void TlsClock(void *runtime)
{
    Services *rt = runtime;
    Clock t = {0};
    static const unsigned md[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (!rt || !rt->get || rt->get(&t, 0) || t.year < 2024 || t.year > 2099 || !t.month ||
        t.month > 12 || !t.day || t.day > md[t.month - 1] + (t.month == 2 && leap(t.year)) ||
        t.hour > 23 || t.min > 59 || t.sec > 59)
        return;
    unsigned days = 719528;
    for (unsigned y = 1970; y < t.year; y++)
        days += 365 + leap(y);
    for (unsigned m = 1; m < t.month; m++)
        days += md[m - 1] + (m == 2 && leap(t.year));
    // Korean Windows machines typically keep local time in RTC.
    int zone = t.zone == 2047 ? 540 : t.zone;
    if (zone < -1440 || zone > 1440)
        return;
    epoch = (days + t.day - 1) * 86400ULL + t.hour * 3600 + t.min * 60 + t.sec - zone * 60;
}

static int seed(void)
{
    int c[4];
    unsigned long long r[6] = {0};
    __cpuid(c, 1);
    if (!(c[2] & (1 << 30)))
        return 0;
    for (int i = 0; i < 6; i++) {
        int j = 0;
        while (!_rdrand64_step(r + i))
            if (++j == 16)
                return 0;
        if (!r[i] || r[i] == ~0ULL || (i && r[i] == r[i - 1]))
            return 0;
    }
    br_ssl_engine_inject_entropy(&client.eng, r, sizeof r);
    for (int i = 0; i < 6; i++)
        ((volatile unsigned long long *)r)[i] = 0;
    return 1;
}

static int exchange(const char *name, const unsigned char *req, unsigned len, TlsRead rd,
                    TlsWrite wr, void *ctx, TlsOutput output, NetworkLog log)
{
    static const uint16_t suites[] = {0xcca9, 0xcca8, 0xc02b, 0xc02f, 0xc02c, 0xc030};
    br_sslio_context io;
    if (!epoch) {
        log("TLS CLOCK ERROR");
        return 0;
    }
    unsigned long long now = epoch + ReadTimerSeconds();
    initRoots();
    br_ssl_client_init_full(&client, &chain, roots, sizeof roots / sizeof roots[0]);
    br_ssl_engine_set_versions(&client.eng, BR_TLS12, BR_TLS12);
    br_ssl_engine_set_suites(&client.eng, suites, sizeof suites / sizeof suites[0]);
    br_ssl_engine_add_flags(&client.eng, BR_OPT_NO_RENEGOTIATION);
    br_x509_minimal_set_time(&chain, (unsigned)(now / 86400), (unsigned)(now % 86400));
    br_ssl_engine_set_buffer(&client.eng, iobuf, sizeof iobuf, 1);
    if (!seed()) {
        log("TLS RDRAND FAILED");
        return 0;
    }
    if (!br_ssl_client_reset(&client, name, 0)) {
        log("TLS CLIENT RESET FAILED");
        return 0;
    }
    log("TLS FRESH CONTEXT / READY");
    br_sslio_init(&io, &client.eng, rd, ctx, wr, ctx);
    int received = 0;
    int writeOK = br_sslio_write_all(&io, req, len);
    int flushOK = writeOK == 0 ? br_sslio_flush(&io) : -1;
    if (writeOK == 0 && flushOK == 0) {
        log("TLS 1.2 VERIFIED");
        for (;;) {
            int n = br_sslio_read(&io, plain, sizeof plain);
            if (n <= 0)
                break;
            received = 1;
            int result = output(log, plain, (unsigned)n);
            if (result < 0)
                return 0;
            if (result > 0)
                return 1;
        }
    } else {
        log(writeOK < 0 ? "TLS HANDSHAKE / WRITE FAILED" : "TLS HANDSHAKE / FLUSH FAILED");
    }
    unsigned err = (unsigned)br_ssl_engine_last_error(&client.eng);
    if (!err && client.eng.shutdown_recv && received)
        return 1;
    if (err == BR_ERR_X509_NOT_TRUSTED)
        log("TLS UNTRUSTED CA");
    else if (err == BR_ERR_X509_BAD_SERVER_NAME)
        log("TLS HOST MISMATCH");
    else if (err == BR_ERR_X509_EXPIRED)
        log("TLS CERT DATE / CHECK CLOCK");
    else if (err == BR_ERR_IO)
        log("TLS IO / TCP RX OR TX FAILED");
    else if (!err && !client.eng.shutdown_recv)
        log("TLS CLOSE_NOTIFY MISSING");
    else if (!err)
        log("TLS NO HTTP DATA");
    else {
        char msg[] = "TLS ERROR 000";
        for (int i = 12; i >= 10; i--) {
            msg[i] = (char)('0' + err % 10);
            err /= 10;
        }
        log(msg);
    }
    return 0;
}

static void wipe(void *p, size_t n)
{
    volatile unsigned char *v = p;
    while (n--)
        *v++ = 0;
}

int TlsGet(const char *name, const unsigned char *req, unsigned len, TlsRead rd, TlsWrite wr,
           void *ctx, TlsOutput output, NetworkLog log)
{
    wipe(&client, sizeof client);
    wipe(&chain, sizeof chain);
    wipe(iobuf, sizeof iobuf);
    wipe(plain, sizeof plain);
    int ok = exchange(name, req, len, rd, wr, ctx, output, log);
    wipe(&client, sizeof client);
    wipe(&chain, sizeof chain);
    wipe(iobuf, sizeof iobuf);
    wipe(plain, sizeof plain);
    return ok;
}
