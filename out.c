#include "fq.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <pthread.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <errno.h>

#define FLUSH_AT (16 * 1024)

static struct {
    int fd;
    bool own, color, json, broken;
    int preview;
    pthread_mutex_t lock;
} O = {.lock = PTHREAD_MUTEX_INITIALIZER};

static void sink(const wchar_t *s, size_t n)
{
    if (O.broken)
        return;
    size_t bytes;
    char *text = encode(s, n, &bytes);
    size_t sent = 0;
    while (sent < bytes) {
        ssize_t done = write(O.fd, text + sent, bytes - sent);
        if (done < 0 && errno == EINTR)
            continue;
        if (done <= 0) {
            O.broken = true;
            fq_stop = true;
            break;
        }
        sent += (size_t)done;
    }
    free(text);
}

static void put(wchar_t **buf, size_t *len, size_t *cap, const wchar_t *s, size_t n)
{
    if (*len + n > *cap) {
        *cap = (*len + n) * 2 + 256;
        *buf = xrealloc(*buf, *cap * sizeof **buf);
    }
    memcpy(*buf + *len, s, n * sizeof **buf);
    *len += n;
}

static void puta(wchar_t **buf, size_t *len, size_t *cap, const char *s)
{
    wchar_t tmp[128];
    size_t n = 0;
    while (*s) {
        tmp[n++] = (unsigned char)*s++;
        if (n == 128) {
            put(buf, len, cap, tmp, n);
            n = 0;
        }
    }
    put(buf, len, cap, tmp, n);
}

#define ESC_DIR L"\x1b[1;34m"
#define ESC_PARENT L"\x1b[34m"
#define ESC_RESET L"\x1b[0m"

static void line(wchar_t **buf, size_t *len, size_t *cap, const Hit *h)
{
    if (!O.color) {
        put(buf, len, cap, h->path, h->len);
    } else if (h->dir) {
        put(buf, len, cap, ESC_DIR, 7);
        put(buf, len, cap, h->path, h->len);
        put(buf, len, cap, ESC_RESET, 4);
    } else {
        if (h->name) {
            put(buf, len, cap, ESC_PARENT, 5);
            put(buf, len, cap, h->path, h->name);
            put(buf, len, cap, ESC_RESET, 4);
        }
        put(buf, len, cap, h->path + h->name, h->len - h->name);
    }
    put(buf, len, cap, L"\n", 1);
}

static void human_size(uint64_t n, char *s, size_t cap)
{
    if (n < 1024)
        snprintf(s, cap, "%llu bytes", (unsigned long long)n);
    else if (n < 1024 * 1024)
        snprintf(s, cap, "%.1f KB", n / 1024.0);
    else if (n < 1024ULL * 1024 * 1024)
        snprintf(s, cap, "%.1f MB", n / (1024.0 * 1024));
    else
        snprintf(s, cap, "%.1f GB", n / (1024.0 * 1024 * 1024));
}

static bool looks_like_text(const unsigned char *b, size_t n)
{
    size_t ok = 0, m = n < 512 ? n : 512;
    for (size_t i = 0; i < m; i++) {
        if (b[i] == 0)
            return false;
        ok += b[i] >= 0x20 || b[i] == '\t' || b[i] == '\n' || b[i] == '\r';
    }
    return m == 0 || ok * 100 >= m * 95;
}

static void preview(wchar_t **buf, size_t *len, size_t *cap, const Hit *h)
{
    if (h->dir) {
        puta(buf, len, cap, "  [Directory]\n\n");
        return;
    }
    char *name = utf8(h->open);
    int fd = open(name, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    free(name);
    struct stat st;
    if (fd < 0 || fstat(fd, &st) || !S_ISREG(st.st_mode)) {
        if (fd >= 0)
            close(fd);
        puta(buf, len, cap, "  [cannot open]\n\n");
        return;
    }
    static unsigned char raw[64 * 1024];
    size_t n = 0;
    while (n < sizeof raw) {
        ssize_t k = read(fd, raw + n, sizeof raw - n);
        if (k < 0 && errno == EINTR)
            continue;
        if (k <= 0)
            break;
        n += (size_t)k;
    }
    close(fd);

    int type = type_of_name(h->path + h->name, h->len - h->name);
    bool utf16 = n >= 2 && raw[0] == 0xFF && raw[1] == 0xFE;
    if (!utf16 && type != TYPE_TEXT && !looks_like_text(raw, n)) {
        char s[96], size[32];
        human_size(h->size, size, sizeof size);
        snprintf(s, sizeof s, "  Type: %s, Size: %s\n\n", type_label(type), size);
        puta(buf, len, cap, s);
        return;
    }

    wchar_t *text;
    size_t tn;
    if (utf16) {
        tn = (n - 2) / 2;
        text = xmalloc(tn * sizeof *text);
        for (size_t pos = 0; pos < tn; pos++)
            text[pos] = raw[2 + pos * 2] | (raw[3 + pos * 2] << 8);
    } else {
        size_t skip = n >= 3 && !memcmp(raw, "\xef\xbb\xbf", 3) ? 3 : 0;
        text = decode((char *)raw + skip, n - skip, &tn);
    }

    int lines = 0;
    size_t i = 0;
    while (i < tn && lines < O.preview) {
        size_t start = i;
        while (i < tn && text[i] != '\n')
            i++;
        size_t end = i;
        if (end > start && text[end - 1] == '\r')
            end--;
        puta(buf, len, cap, "  ");
        if (end - start > 100) {
            put(buf, len, cap, text + start, 97);
            puta(buf, len, cap, "...");
        } else {
            put(buf, len, cap, text + start, end - start);
        }
        puta(buf, len, cap, "\n");
        lines++;
        if (i < tn)
            i++;
    }
    free(text);
    if (lines == 0)
        puta(buf, len, cap, "  [empty file]\n");
    else if (i < tn || h->size > n)
        puta(buf, len, cap, "  [...]\n");
    puta(buf, len, cap, "\n");
}

void out_flush(OutBuf *b)
{
    if (!b->len)
        return;
    pthread_mutex_lock(&O.lock);
    sink(b->buf, b->len);
    pthread_mutex_unlock(&O.lock);
    b->len = 0;
}

void out_hit(OutBuf *b, const Hit *h)
{
    if (O.json) {
        if (b->nrec == b->caprec) {
            b->caprec = b->caprec ? b->caprec * 2 : 256;
            b->recs = xrealloc(b->recs, b->caprec * sizeof *b->recs);
        }
        Rec r = {wdup(h->path, h->len), h->dir, h->size, h->mtime, h->ctime};
        b->recs[b->nrec++] = r;
        return;
    }
    if (O.preview) {
        static wchar_t *pbuf;
        static size_t plen, pcap;
        pthread_mutex_lock(&O.lock);
        plen = 0;
        line(&pbuf, &plen, &pcap, h);
        preview(&pbuf, &plen, &pcap, h);
        sink(pbuf, plen);
        pthread_mutex_unlock(&O.lock);
        return;
    }
    line(&b->buf, &b->len, &b->cap, h);
    if (b->len >= FLUSH_AT)
        out_flush(b);
}

static void json_str(wchar_t **buf, size_t *len, size_t *cap, const wchar_t *s)
{
    put(buf, len, cap, L"\"", 1);
    for (; *s; s++) {
        wchar_t c = *s;
        char esc[8];
        switch (c) {
        case '"': puta(buf, len, cap, "\\\""); break;
        case '\\': puta(buf, len, cap, "\\\\"); break;
        case '\b': puta(buf, len, cap, "\\b"); break;
        case '\f': puta(buf, len, cap, "\\f"); break;
        case '\n': puta(buf, len, cap, "\\n"); break;
        case '\r': puta(buf, len, cap, "\\r"); break;
        case '\t': puta(buf, len, cap, "\\t"); break;
        default:
            if (c < 0x20 || (c >= 0xd800 && c <= 0xdfff)) {
                snprintf(esc, sizeof esc, "\\u%04x", c);
                puta(buf, len, cap, esc);
            } else {
                put(buf, len, cap, &c, 1);
            }
        }
    }
    put(buf, len, cap, L"\"", 1);
}

static void iso_time(int64_t t, char *s, size_t cap)
{
    time_t seconds = t;
    struct tm value;
    if (!gmtime_r(&seconds, &value) || !strftime(s, cap, "%Y-%m-%dT%H:%M:%S", &value))
        snprintf(s, cap, "invalid-date");
}

void out_finish(OutBuf *bufs, int n)
{
    for (int i = 0; i < n; i++)
        out_flush(&bufs[i]);
    if (!O.json)
        return;

    size_t count = 0;
    for (int i = 0; i < n; i++)
        count += bufs[i].nrec;

    wchar_t *buf = NULL;
    size_t len = 0, cap = 0;
    char s[512];
    puta(&buf, &len, &cap, "{\n  \"type\": \"search\",\n  \"version\": \"" FQ_VERSION "\",\n");
    snprintf(s, sizeof s, "  \"count\": %llu,\n  \"results\": [\n", (unsigned long long)count);
    puta(&buf, &len, &cap, s);

    size_t k = 0;
    pthread_mutex_lock(&O.lock);
    for (int i = 0; i < n; i++) {
        for (size_t j = 0; j < bufs[i].nrec; j++) {
            const Rec *r = &bufs[i].recs[j];
            char mod[48], cre[48];
            iso_time(r->mtime, mod, sizeof mod);
            iso_time(r->ctime, cre, sizeof cre);
            puta(&buf, &len, &cap, "    {\n      \"path\": ");
            json_str(&buf, &len, &cap, r->path);
            snprintf(s, sizeof s,
                     ",\n      \"directory\": %s,\n      \"size\": %llu,\n"
                     "      \"modified\": \"%s\",\n      \"created\": \"%s\"\n    }%s\n",
                     r->dir ? "true" : "false", (unsigned long long)r->size, mod, cre,
                     ++k < count ? "," : "");
            puta(&buf, &len, &cap, s);
            if (len > 64 * 1024) {
                sink(buf, len);
                len = 0;
            }
        }
    }
    puta(&buf, &len, &cap, "  ]\n}\n");
    sink(buf, len);
    pthread_mutex_unlock(&O.lock);
    free(buf);
}

bool out_open(const OutOptions *o)
{
    O.json = o->json;
    O.preview = o->preview;
    O.fd = STDOUT_FILENO;
    if (o->out_file) {
        char *name = utf8(o->out_file);
        O.fd = open(name, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0666);
        if (O.fd < 0)
            fq_err("fq: cannot write '%s'\n", name);
        free(name);
        if (O.fd < 0)
            return false;
        O.own = true;
    }
    const char *no_color = getenv("NO_COLOR");
    O.color = !O.json && !O.own && (o->color == COLOR_ALWAYS ||
              (o->color == COLOR_AUTO && isatty(O.fd) && (!no_color || !*no_color)));
    return true;
}

bool out_close(void)
{
    if (O.own && close(O.fd))
        O.broken = true;
    return !O.broken;
}

void fq_err(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
}
