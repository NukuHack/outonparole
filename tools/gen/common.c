#include "common.h"
#ifdef HAVE_LZMA
#include <lzma.h>
#endif
#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#define MKDIR(p) _mkdir(p)
#else
#define MKDIR(p) mkdir(p, 0777)
#endif

void die(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    fputs("gen: ", stderr);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
    exit(1);
}

void *xmalloc(size_t n)
{
    void *p = malloc(n ? n : 1);
    if (!p) die("out of memory");
    return p;
}

void *xrealloc(void *p, size_t n)
{
    p = realloc(p, n ? n : 1);
    if (!p) die("out of memory");
    return p;
}

char *xstrdup(const char *s)
{
    size_t n = strlen(s) + 1;
    return memcpy(xmalloc(n), s, n);
}

static void str_grow(Str *s, size_t extra)
{
    if (s->len + extra + 1 <= s->cap) return;
    size_t cap = s->cap ? s->cap : 256;
    while (cap < s->len + extra + 1) cap *= 2;
    s->p = xrealloc(s->p, cap);
    s->cap = cap;
}

void str_put(Str *s, const void *d, size_t n)
{
    str_grow(s, n);
    if (n) memcpy(s->p + s->len, d, n);
    s->len += n;
    s->p[s->len] = 0;
}

void str_puts(Str *s, const char *z) { str_put(s, z, strlen(z)); }

void str_printf(Str *s, const char *fmt, ...)
{
    va_list ap, ap2;
    va_start(ap, fmt);
    va_copy(ap2, ap);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (n < 0) die("printf failed");
    str_grow(s, (size_t)n);
    vsnprintf(s->p + s->len, (size_t)n + 1, fmt, ap2);
    va_end(ap2);
    s->len += (size_t)n;
}

unsigned char *slurp(const char *path, size_t *n)
{
    FILE *f = fopen(path, "rb");
    if (!f) die("cannot open %s: %s", path, strerror(errno));
    size_t cap = 1 << 16, len = 0;
    unsigned char *buf = xmalloc(cap + 1);
    for (;;) {
        size_t got = fread(buf + len, 1, cap - len, f);
        len += got;
        if (len < cap) break;
        cap *= 2;
        buf = xrealloc(buf, cap + 1);
    }
    if (ferror(f)) die("cannot read %s", path);
    fclose(f);
    buf[len] = 0;
    if (n) *n = len;
    return buf;
}

char *slurp_text(const char *path, size_t *n)
{
    size_t len;
    char *b = (char *)slurp(path, &len), *w = b;
    for (size_t i = 0; i < len; i++) {
        if (b[i] == '\r' && i + 1 < len && b[i + 1] == '\n') continue;
        *w++ = b[i];
    }
    *w = 0;
    if (n) *n = (size_t)(w - b);
    return b;
}

void spit(const char *path, const void *d, size_t n)
{
    FILE *f = fopen(path, "wb");
    if (!f) die("cannot write %s: %s", path, strerror(errno));
    if (n && fwrite(d, 1, n, f) != n) die("short write to %s", path);
    if (fclose(f)) die("cannot write %s", path);
}

int file_exists(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0;
}

void make_dirs(const char *path)
{
    char *t = xstrdup(path);
    for (char *q = t + 1; *q; q++) {
        if (*q != '/') continue;
        *q = 0;
        MKDIR(t);
        *q = '/';
    }
    if (MKDIR(t) && errno != EEXIST) die("cannot create %s: %s", path, strerror(errno));
    free(t);
}

void csv_body(Str *s, const unsigned char *d, size_t n, int per)
{
    for (size_t i = 0; i < n; i += (size_t)per) {
        if (i) str_puts(s, ",\n");
        for (size_t j = i; j < i + (size_t)per && j < n; j++) str_printf(s, j > i ? ",%u" : "%u", d[j]);
    }
}

int is_word(int c) { return isalnum((unsigned char)c) || c == '_'; }


#ifdef HAVE_LZMA
size_t lz_pack(const unsigned char *in, size_t n, int lc, unsigned dict, unsigned char **out)
{
    lzma_options_lzma opt;
    if (lzma_lzma_preset(&opt, 9 | LZMA_PRESET_EXTREME)) die("lzma preset");
    opt.lc = (uint32_t)lc;
    opt.lp = 0;
    opt.pb = 0;
    opt.dict_size = dict;
    lzma_filter filters[2] = { { LZMA_FILTER_LZMA1, &opt }, { LZMA_VLI_UNKNOWN, NULL } };
    size_t cap = n + n / 2 + 4096, pos = 1;
    unsigned char *buf = xmalloc(cap);
    buf[0] = (unsigned char)lc;
    lzma_ret r = lzma_raw_buffer_encode(filters, NULL, in, n, buf, &pos, cap);
    if (r != LZMA_OK) die("lzma encode failed (%d)", (int)r);
    *out = buf;
    return pos;
}
#endif
