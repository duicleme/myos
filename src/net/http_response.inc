// Shared foreground HTTP/1.x framing. Only headers and a bounded preview
// are retained; decoded transfer body bytes go directly to the file writer.
#define HTTP_HEAD_LIMIT 65536u
#define HTTP_PREVIEW 4096u
#define HTTP_LOCATION 1024u

enum {
    HS_STATUS,
    HS_HEADER,
    HS_FIXED,
    HS_EOF,
    HS_CHUNK,
    HS_DATA,
    HS_CR,
    HS_LF,
    HS_TRAILER,
    HS_DONE,
    HS_FAIL
};

static struct {
    int state, status, hasLength, chunked, hasLocation, isRedirect, save, cr;
    U lineN, headerBytes, interim, preview, linePos;
    unsigned long long body, left, length, nextProgress, raw;
    char line[4096], location[HTTP_LOCATION], previewLine[81];
} response;

static int httpEq(const char *a, const char *b)
{
    while (*a && *b) {
        U x = (B)*a++, y = (B)*b++;
        if (x >= 'A' && x <= 'Z')
            x += 32;
        if (y >= 'A' && y <= 'Z')
            y += 32;
        if (x != y)
            return 0;
    }
    return *a == *b;
}

static int httpPrefix(const char *a, const char *b)
{
    while (*b) {
        U x = (B)*a++, y = (B)*b++;
        if (x >= 'A' && x <= 'Z')
            x += 32;
        if (y >= 'A' && y <= 'Z')
            y += 32;
        if (x != y)
            return 0;
    }
    return 1;
}

static void httpNumber(NetworkLog log, const char *label, unsigned long long value)
{
    char msg[80], rev[21];
    U i = 0, j = 0;
    while (*label && i < 56)
        msg[i++] = *label++;
    do {
        rev[j++] = (char)('0' + value % 10);
        value /= 10;
    } while (value);
    while (j)
        msg[i++] = rev[--j];
    msg[i] = 0;
    log(msg);
}

static void httpReset(int save)
{
    zero((B *)&response, (U)sizeof response);
    response.save = save;
    response.nextProgress = 65536;
}

static int httpFail(NetworkLog log, const char *why)
{
    response.state = HS_FAIL;
    log(why);
    return -1;
}

static void httpPreviewFlush(NetworkLog log)
{
    if (response.linePos) {
        response.previewLine[response.linePos] = 0;
        log(response.previewLine);
        response.linePos = 0;
    }
}

static void httpProgress(NetworkLog log)
{
    httpNumber(log, "HTTP BODY BYTES ", response.body);
    if (response.hasLength && response.length) {
        // FAT32 downloads have a 32-bit limit, but display-only may be larger.
        unsigned long long pct = response.length <= 0xffffffffULL
                                     ? response.body * 100 / response.length
                                     : response.body / (response.length / 100);
        httpNumber(log, "HTTP PROGRESS % ", pct > 100 ? 100 : pct);
    }
}

static int httpBody(NetworkLog log, const B *b, U n)
{
    if (response.body + n < response.body)
        return httpFail(log, "HTTP BODY SIZE OVERFLOW");
    if (response.save && !FatDownloadWrite(b, n))
        return httpFail(log, "HTTP FILE WRITE / SIZE FAILED");
    response.body += n;
    if (!response.save) {
        for (U k = 0; k < n && response.preview < HTTP_PREVIEW; k++, response.preview++) {
            B c = b[k];
            if (c == 13)
                continue;
            if (c == 10 || response.linePos == 80) {
                httpPreviewFlush(log);
                if (c == 10)
                    continue;
            }
            response.previewLine[response.linePos++] = (char)(c >= 32 && c < 127 ? c : '.');
        }
    }
    if (response.body >= response.nextProgress) {
        httpPreviewFlush(log);
        if (!response.save && response.preview == HTTP_PREVIEW && response.nextProgress == 65536)
            log("HTTP PREVIEW ONLY / USE OUTPUT FILE FOR FULL BODY");
        httpProgress(log);
        response.nextProgress = response.body + 65536;
    }
    return 0;
}

static int httpDecimal(const char *s, unsigned long long *v)
{
    unsigned long long n = 0;
    if (!*s)
        return 0;
    while (*s) {
        U d = (U)((B)*s++ - '0');
        if (d > 9 || n > (~0ULL - d) / 10)
            return 0;
        n = n * 10 + d;
    }
    *v = n;
    return 1;
}

static int httpHeaderEnd(NetworkLog log)
{
    if (response.status >= 100 && response.status < 200) {
        if (response.status == 101 || ++response.interim > 8)
            return httpFail(log, "HTTP UNSUPPORTED INTERIM RESPONSE");
        response.state = HS_STATUS;
        response.hasLength = response.chunked = response.hasLocation = 0;
        response.length = 0;
        return 0;
    }
    if (response.chunked && response.hasLength)
        return httpFail(log, "HTTP CONFLICTING BODY FRAMING");
    if (response.status == 301 || response.status == 302 || response.status == 303 ||
        response.status == 307 || response.status == 308) {
        if (!response.hasLocation)
            return httpFail(log, "HTTP REDIRECT MISSING LOCATION");
        response.isRedirect = 1;
        response.state = HS_DONE;
        return 1;
    }
    if (response.status < 200 || response.status >= 300)
        return httpFail(log, "HTTP NON-SUCCESS STATUS");
    if (response.status == 206)
        return httpFail(log, "HTTP UNREQUESTED PARTIAL RESPONSE");
    if (response.status == 204 || response.status == 205) {
        response.state = HS_DONE;
        return 1;
    }
    if (response.save && response.hasLength && response.length > 0xffffffffULL)
        return httpFail(log, "HTTP EXCEEDS FAT32 FILE LIMIT");
    if (response.chunked) {
        response.state = HS_CHUNK;
        log("HTTP CHUNKED BODY");
    } else if (response.hasLength) {
        response.left = response.length;
        httpNumber(log, "HTTP CONTENT LENGTH ", response.length);
        if (!response.left) {
            response.state = HS_DONE;
            return 1;
        }
        response.state = HS_FIXED;
    } else {
        response.state = HS_EOF;
        log("HTTP CLOSE-DELIMITED BODY");
    }
    return 0;
}

static int httpLineEnd(NetworkLog log)
{
    char *s = response.line;
    if (response.state == HS_STATUS) {
        if (response.lineN < 12 || (!httpPrefix(s, "HTTP/1.0 ") && !httpPrefix(s, "HTTP/1.1 ")) ||
            s[9] < '1' || s[9] > '5' || s[10] < '0' || s[10] > '9' || s[11] < '0' || s[11] > '9' ||
            (s[12] && s[12] != ' '))
            return httpFail(log, "HTTP BAD STATUS LINE");
        response.status = (s[9] - '0') * 100 + (s[10] - '0') * 10 + s[11] - '0';
        log(s);
        response.state = HS_HEADER;
    } else if (response.state == HS_HEADER) {
        if (!*s)
            return httpHeaderEnd(log);
        char *p = s;
        while (*p && *p != ':') {
            if ((B)*p <= 32 || (B)*p >= 127)
                return httpFail(log, "HTTP BAD HEADER");
            p++;
        }
        if (p == s || !*p)
            return httpFail(log, "HTTP BAD HEADER");
        *p++ = 0;
        while (*p == ' ' || *p == '\t')
            p++;
        char *end = p;
        while (*end)
            end++;
        while (end > p && (end[-1] == ' ' || end[-1] == '\t'))
            *--end = 0;
        if (httpEq(s, "Content-Length")) {
            unsigned long long n;
            if (!httpDecimal(p, &n) || (response.hasLength && response.length != n))
                return httpFail(log, "HTTP INVALID CONTENT LENGTH");
            response.length = n;
            response.hasLength = 1;
        } else if (httpEq(s, "Transfer-Encoding")) {
            if (response.chunked || !httpEq(p, "chunked"))
                return httpFail(log, "HTTP UNSUPPORTED TRANSFER ENCODING");
            response.chunked = 1;
        } else if (httpEq(s, "Location")) {
            U n = 0;
            if (response.hasLocation || !*p)
                return httpFail(log, "HTTP INVALID LOCATION");
            while (*p) {
                if (n + 1 >= HTTP_LOCATION || (B)*p <= 32 || (B)*p >= 127)
                    return httpFail(log, "HTTP INVALID LOCATION");
                response.location[n++] = *p++;
            }
            response.location[n] = 0;
            response.hasLocation = 1;
        } else if (httpEq(s, "Content-Encoding") && !httpEq(p, "identity")) {
            log("HTTP CONTENT ENCODING RETAINED / NOT DECOMPRESSED");
        }
    } else if (response.state == HS_CHUNK) {
        unsigned long long n = 0;
        U digits = 0;
        while (*s && *s != ';') {
            U d = (B)*s++;
            if (d >= '0' && d <= '9')
                d -= '0';
            else if (d >= 'a' && d <= 'f')
                d = d - 'a' + 10;
            else if (d >= 'A' && d <= 'F')
                d = d - 'A' + 10;
            else
                return httpFail(log, "HTTP BAD CHUNK SIZE");
            if (n > (~0ULL - d) / 16)
                return httpFail(log, "HTTP CHUNK OVERFLOW");
            n = n * 16 + d;
            digits++;
        }
        if (!digits)
            return httpFail(log, "HTTP BAD CHUNK SIZE");
        response.left = n;
        response.state = n ? HS_DATA : HS_TRAILER;
    } else if (response.state == HS_TRAILER) {
        if (!*s) {
            response.state = HS_DONE;
            return 1;
        }
        // Trailers cannot redefine message framing.
        char *p = s;
        while (*p && *p != ':')
            p++;
        if (p == s || !*p)
            return httpFail(log, "HTTP BAD TRAILER");
        *p = 0;
        if (httpEq(s, "content-length") || httpEq(s, "transfer-encoding"))
            return httpFail(log, "HTTP FORBIDDEN TRAILER");
    }
    return 0;
}

static int httpOutput(NetworkLog log, const B *b, U n)
{
    response.raw += n;
    while (n) {
        if (response.state == HS_DONE)
            return 1;
        if (response.state == HS_FAIL)
            return -1;
        if (response.state == HS_FIXED || response.state == HS_DATA || response.state == HS_EOF) {
            U k = n;
            if (response.state != HS_EOF && response.left < k)
                k = (U)response.left;
            if (httpBody(log, b, k) < 0)
                return -1;
            b += k;
            n -= k;
            if (response.state != HS_EOF) {
                response.left -= k;
                if (!response.left) {
                    if (response.state == HS_FIXED) {
                        response.state = HS_DONE;
                        return 1;
                    }
                    response.state = HS_CR;
                }
            }
            continue;
        }
        B ch = *b++;
        n--;
        if (response.state == HS_CR) {
            if (ch != 13)
                return httpFail(log, "HTTP BAD CHUNK CRLF");
            response.state = HS_LF;
            continue;
        }
        if (response.state == HS_LF) {
            if (ch != 10)
                return httpFail(log, "HTTP BAD CHUNK CRLF");
            response.state = HS_CHUNK;
            continue;
        }
        if ((response.state == HS_STATUS || response.state == HS_HEADER ||
             response.state == HS_TRAILER) &&
            ++response.headerBytes > HTTP_HEAD_LIMIT)
            return httpFail(log, "HTTP HEADER/TRAILER LIMIT");
        if (response.cr) {
            if (ch != 10)
                return httpFail(log, "HTTP BAD LINE ENDING");
            response.cr = 0;
            response.line[response.lineN] = 0;
            int r = httpLineEnd(log);
            response.lineN = 0;
            if (r)
                return r;
        } else if (ch == 13)
            response.cr = 1;
        else {
            if ((ch < 32 && ch != 9) || ch == 127 || response.lineN + 1 >= sizeof response.line)
                return httpFail(log, "HTTP INVALID OR LONG HEADER/CHUNK LINE");
            response.line[response.lineN++] = (char)ch;
        }
    }
    return response.state == HS_DONE ? 1 : 0;
}

static int httpEnd(NetworkLog log, int cleanClose)
{
    if (response.state == HS_DONE)
        return 1;
    if (response.state == HS_EOF && cleanClose) {
        response.state = HS_DONE;
        return 1;
    }
    if (response.state != HS_FAIL)
        httpFail(log, "HTTP INCOMPLETE RESPONSE");
    return 0;
}
