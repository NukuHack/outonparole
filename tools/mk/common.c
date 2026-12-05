#include "common.h"
#include <ctype.h>
#include <errno.h>
#include <lzma.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <dirent.h>
#ifdef _WIN32
#include <direct.h>
#include <process.h>
#include <windows.h>
#define MKDIR(p) _mkdir(p)
#else
#include <sys/wait.h>
#include <unistd.h>
#define MKDIR(p) mkdir(p, 0777)
#endif

void die(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    fputs("mk: ", stderr);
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

void csv_body(Str *s, const unsigned char *d, size_t n, int per)
{
    for (size_t i = 0; i < n; i += (size_t)per) {
        if (i) str_puts(s, ",\n");
        for (size_t j = i; j < i + (size_t)per && j < n; j++) str_printf(s, j > i ? ",%u" : "%u", d[j]);
    }
}

int is_word(int c) { return isalnum((unsigned char)c) || c == '_'; }

void rm_rf(const char *path)
{
    struct stat st;
    if (stat(path, &st)) return;
    if (S_ISDIR(st.st_mode)) {
        DIR *d = opendir(path);
        if (d) {
            for (struct dirent *e; (e = readdir(d));) {
                if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
                char *sub = xmalloc(strlen(path) + strlen(e->d_name) + 2);
                sprintf(sub, "%s/%s", path, e->d_name);
                rm_rf(sub);
                free(sub);
            }
            closedir(d);
        }
        rmdir(path);
    } else {
        remove(path);
    }
}

void copy_tree(const char *from, const char *to)
{
    struct stat st;
    if (stat(from, &st)) die("cannot read %s: %s", from, strerror(errno));
    if (S_ISDIR(st.st_mode)) {
        make_dirs(to);
        DIR *d = opendir(from);
        if (!d) die("cannot open %s", from);
        for (struct dirent *e; (e = readdir(d));) {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
            char *a = xmalloc(strlen(from) + strlen(e->d_name) + 2), *b = xmalloc(strlen(to) + strlen(e->d_name) + 2);
            sprintf(a, "%s/%s", from, e->d_name);
            sprintf(b, "%s/%s", to, e->d_name);
            copy_tree(a, b);
            free(a);
            free(b);
        }
        closedir(d);
    } else {
        size_t n;
        unsigned char *b = slurp(from, &n);
        spit(to, b, n);
        free(b);
#ifndef _WIN32
        chmod(to, st.st_mode & 0777);
#endif
    }
}

char *find_in_path(const char *cmd)
{
    const char *path = getenv("PATH");
    if (!path) return NULL;
#ifdef _WIN32
    const char sep = ';';
#else
    const char sep = ':';
#endif
    if (strchr(cmd, '/')) return access(cmd, 1) == 0 ? xstrdup(cmd) : NULL;
    for (const char *p = path; *p;) {
        const char *e = strchr(p, sep);
        size_t n = e ? (size_t)(e - p) : strlen(p);
        char *full = xmalloc(n + strlen(cmd) + 8);
        sprintf(full, "%.*s/%s", (int)n, n ? p : ".", cmd);
        if (!n) sprintf(full, "./%s", cmd);
        struct stat st;
        int ok = !stat(full, &st) && S_ISREG(st.st_mode) && !access(full, 1);
#ifdef _WIN32
        if (!ok) { strcat(full, ".exe"); ok = !stat(full, &st) && S_ISREG(st.st_mode); }
#endif
        if (ok) return full;
        free(full);
        if (!e) break;
        p = e + 1;
    }
    return NULL;
}

char *full_path(const char *path)
{
#ifdef _WIN32
    char buf[4096];
    return _fullpath(buf, path, sizeof buf) ? xstrdup(buf) : xstrdup(path);
#else
    char *r = realpath(path, NULL);
    if (r) return r;
    if (path[0] == '/') return xstrdup(path);
    char cwd[4096];
    if (!getcwd(cwd, sizeof cwd)) return xstrdup(path);
    char *o = xmalloc(strlen(cwd) + strlen(path) + 2);
    sprintf(o, "%s/%s", cwd, path);
    return o;
#endif
}

int run_shell(const char *cmd)
{
#ifdef _WIN32
    char *q = xmalloc(strlen(cmd) + 3);
    sprintf(q, "\"%s\"", cmd);
    int r = (int)_spawnlp(_P_WAIT, "sh", "sh", "-c", q, (char *)NULL);
    free(q);
    return r;
#else
    int r = system(cmd);
    return r == -1 ? 1 : WIFEXITED(r) ? WEXITSTATUS(r) : 1;
#endif
}

int run_parallel(char **cmds, int n)
{
    int failed = 0;
#ifdef _WIN32
    intptr_t *h = xmalloc((size_t)n * sizeof *h);
    for (int i = 0; i < n; i++) {
        char *q = xmalloc(strlen(cmds[i]) + 3);
        sprintf(q, "\"%s\"", cmds[i]);
        h[i] = _spawnlp(_P_NOWAIT, "sh", "sh", "-c", q, (char *)NULL);
        free(q);
    }
    for (int i = 0; i < n; i++) {
        int status = 1;
        if (h[i] == -1 || _cwait(&status, h[i], 0) == -1 || status) failed++;
    }
    free(h);
#else
    pid_t *pid = xmalloc((size_t)n * sizeof *pid);
    fflush(NULL);
    for (int i = 0; i < n; i++) {
        pid[i] = fork();
        if (pid[i] < 0) die("fork failed");
        if (!pid[i]) {
            execl("/bin/sh", "sh", "-c", cmds[i], (char *)NULL);
            _exit(127);
        }
    }
    for (int i = 0; i < n; i++) {
        int st;
        if (waitpid(pid[i], &st, 0) < 0 || !WIFEXITED(st) || WEXITSTATUS(st)) failed++;
    }
    free(pid);
#endif
    return failed;
}
