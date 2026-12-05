// trims raylib's glad loader in a build copy: only GL entry points and extension flags that something references.
// usage: mk gladtrim <raylib src dir> <names file from the game sources>
#include "common.h"
#include "mk.h"
#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// a set of names: open-addressing hash table of owned strings
typedef struct { char **k; size_t cap, n; } Set;

static size_t hash(const char *s, size_t n)
{
    size_t h = 1469598103934665603ull;
    while (n--) h = (h ^ (unsigned char)*s++) * 1099511628211ull;
    return h;
}

static void set_grow(Set *s)
{
    size_t cap = s->cap ? s->cap * 2 : 4096;
    char **k = xmalloc(cap * sizeof *k);
    memset(k, 0, cap * sizeof *k);
    for (size_t i = 0; i < s->cap; i++) {
        if (!s->k[i]) continue;
        size_t j = hash(s->k[i], strlen(s->k[i])) % cap;
        while (k[j]) j = (j + 1) % cap;
        k[j] = s->k[i];
    }
    free(s->k);
    s->k = k;
    s->cap = cap;
}

static int set_find(const Set *s, const char *name, size_t n, size_t *slot)
{
    if (!s->cap) return 0;
    size_t i = hash(name, n) % s->cap;
    while (s->k[i]) {
        if (!strncmp(s->k[i], name, n) && !s->k[i][n]) { *slot = i; return 1; }
        i = (i + 1) % s->cap;
    }
    *slot = i;
    return 0;
}

static void set_add(Set *s, const char *name, size_t n)
{
    size_t slot;
    if (set_find(s, name, n, &slot)) return;
    if ((s->n + 1) * 2 > s->cap) {
        set_grow(s);
        set_find(s, name, n, &slot);
    }
    s->k[slot] = xmalloc(n + 1);
    memcpy(s->k[slot], name, n);
    s->k[slot][n] = 0;
    s->n++;
}

static int set_has(const Set *s, const char *name, size_t n)
{
    size_t slot;
    return set_find(s, name, n, &slot);
}

// every word that is `gl[A-Z]\w*` or `GLAD_gl[A-Z]\w*` (a match always starts at a word's first character)
static void tokens(Set *used, const char *b, size_t n)
{
    for (size_t i = 0; i < n;) {
        if (!is_word((unsigned char)b[i])) { i++; continue; }
        size_t j = i;
        while (j < n && is_word((unsigned char)b[j])) j++;
        const char *w = b + i;
        size_t wl = j - i;
        if ((wl > 2 && w[0] == 'g' && w[1] == 'l' && isupper((unsigned char)w[2])) ||
            (wl > 7 && !strncmp(w, "GLAD_gl", 7) && isupper((unsigned char)w[7])))
            set_add(used, w, wl);
        i = j;
    }
}

static void add_file(Set *used, const char *path)
{
    size_t n;
    char *t = slurp_text(path, &n);
    tokens(used, t, n);
    free(t);
}

static const char *skip_ws(const char *p) { while (*p && isspace((unsigned char)*p)) p++; return p; }
static const char *run(const char *p) { while (is_word((unsigned char)*p)) p++; return p; }

// `\s*glad_(gl\w+) = \(PFN\w+\) load\(userptr, "\w+"\);`  -> the group, else NULL
static const char *loader_name(const char *l, size_t *len)
{
    const char *p = skip_ws(l);
    if (strncmp(p, "glad_gl", 7)) return NULL;
    const char *name = p + 5, *e = run(p + 7);
    if (e == p + 7 || strncmp(e, " = (PFN", 7)) return NULL;
    const char *q = run(e + 7);
    if (q == e + 7 || strncmp(q, ") load(userptr, \"", 17)) return NULL;
    const char *r = run(q + 17);
    if (r == q + 17 || strncmp(r, "\");", 3)) return NULL;
    *len = (size_t)(e - name);
    return name;
}

// `\s*(GLAD_GL_\w+) = glad_gl_has_extension\(`
static const char *ext_name(const char *l, size_t *len)
{
    const char *p = skip_ws(l);
    if (strncmp(p, "GLAD_GL_", 8)) return NULL;
    const char *e = run(p + 8);
    if (e == p + 8 || strncmp(e, " = glad_gl_has_extension(", 25)) return NULL;
    *len = (size_t)(e - p);
    return p;
}

int cmd_gladtrim(int argc, char **argv)
{
    if (argc != 2) die("usage: mk gladtrim <raylib src dir> <used names file>");
    const char *d = argv[0];
    Set used = { 0 };
    size_t n;
    char *list = slurp_text(argv[1], &n);
    for (size_t i = 0; i < n;) {
        while (i < n && isspace((unsigned char)list[i])) i++;
        size_t j = i;
        while (j < n && !isspace((unsigned char)list[j])) j++;
        if (j > i) set_add(&used, list + i, j - i);
        i = j;
    }
    free(list);

    DIR *dir = opendir(d);
    if (!dir) die("cannot open %s", d);
    for (struct dirent *e; (e = readdir(dir));) {
        size_t l = strlen(e->d_name);
        if (l > 2 && !strcmp(e->d_name + l - 2, ".c")) {
            char p[4096];
            snprintf(p, sizeof p, "%s/%s", d, e->d_name);
            add_file(&used, p);
        }
    }
    closedir(dir);
    char p[4096];
    snprintf(p, sizeof p, "%s/rlgl.h", d);
    add_file(&used, p);
    set_add(&used, "glGetString", 11);
    set_add(&used, "glGetStringi", 12);
    set_add(&used, "glGetIntegerv", 13);

    snprintf(p, sizeof p, "%s/external/glad.h", d);
    char *text = slurp_text(p, &n);
    Str out = { 0 };
    int dropped = 0, first = 1;
    for (char *l = text;;) {  // split on '\n', drop the loader lines nothing references, rejoin
        char *e = strchr(l, '\n');
        size_t ll = e ? (size_t)(e - l) : strlen(l);
        char *line = xmalloc(ll + 1);
        memcpy(line, l, ll);
        line[ll] = 0;
        size_t nl = 0;
        const char *nm = loader_name(line, &nl);
        if (!nm) nm = ext_name(line, &nl);
        if (nm && !set_has(&used, nm, nl)) {
            dropped++;
        } else {
            if (!first) str_puts(&out, "\n");
            str_put(&out, line, ll);
            first = 0;
        }
        free(line);
        if (!e) break;
        l = e + 1;
    }
    spit(p, out.p ? out.p : "", out.len);
    printf("glad: dropped %d loader lines\n", dropped);
    return 0;
}
