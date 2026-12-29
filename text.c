#include "fq.h"
#include <stdlib.h>
#include <string.h>

double monotonic(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return now.tv_sec + now.tv_nsec / 1e9;
}

wchar_t *decode(const char *s, size_t n, size_t *len)
{
    wchar_t *out = xmalloc((n + 1) * sizeof *out);
    size_t k = 0;
    mbstate_t state = {0};
    while (n) {
        wchar_t ch;
        size_t size = mbrtowc(&ch, s, n, &state);
        if (size == (size_t)-1 || size == (size_t)-2) {
            state = (mbstate_t){0};
            ch = 0xdc00 + (unsigned char)*s;
            size = 1;
        } else if (!size) {
            size = 1;
        }
        if (ch > 0xffff) {
            ch -= 0x10000;
            out[k++] = 0xd800 + (ch >> 10);
            ch = 0xdc00 + (ch & 1023);
        }
        out[k++] = ch;
        n -= size;
        s += size;
    }
    out[k] = 0;
    if (len)
        *len = k;
    return out;
}

char *encode(const wchar_t *s, size_t n, size_t *len)
{
    char *out = xmalloc(n * 4 + 1);
    size_t k = 0;
    mbstate_t state = {0};
    for (size_t i = 0; i < n; i++) {
        wchar_t ch = s[i];
        if (ch >= 0xd800 && ch < 0xdc00 && i + 1 < n &&
            s[i + 1] >= 0xdc00 && s[i + 1] <= 0xdfff) {
            ch = 0x10000 + ((ch - 0xd800) << 10) + s[++i] - 0xdc00;
        } else if (ch >= 0xdc80 && ch <= 0xdcff) {
            out[k++] = (char)(ch - 0xdc00);
            continue;
        } else if (ch >= 0xd800 && ch <= 0xdfff) {
            ch = 0xfffd;
        }
        size_t size = wcrtomb(out + k, ch, &state);
        if (size == (size_t)-1) {
            state = (mbstate_t){0};
            out[k++] = '?';
        } else {
            k += size;
        }
    }
    out[k] = 0;
    if (len)
        *len = k;
    return out;
}

char *utf8(const wchar_t *s)
{
    return encode(s, wcslen(s), NULL);
}
