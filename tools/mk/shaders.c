// release builds only: lifts every `static const char *X = GLSL(...);` out of the given sources into one lzma blob.
// comments go, whitespace collapses, and the pointers are filled by a constructor. usage: mk shaders outdir src.c...
#include "common.h"
#include "mk.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { char *name; int idx; } Name;

// the first `static const char *NAME = GLSL(` at or after `from`; returns its start and sets the name and the end of the match
static char *find_glsl(char *from, char **name, size_t *name_len, char **end)
{
    static const char key[] = "static const char *", tail[] = " = GLSL(";
    for (char *p = from; (p = strstr(p, key)); p++) {
        char *r = p + sizeof key - 1;
        while (is_word((unsigned char)*r)) r++;
        if (r == p + sizeof key - 1 || strncmp(r, tail, sizeof tail - 1)) continue;
        *name = p + sizeof key - 1;
        *name_len = (size_t)(r - *name);
        *end = r + sizeof tail - 1;
        return p;
    }
    return NULL;
}

static void strip_comments(Str *out, const char *b, size_t n)
{
    Str one = { 0 };
    for (size_t i = 0; i < n;) {  // // to end of line (the newline stays)
        if (b[i] == '/' && i + 1 < n && b[i + 1] == '/') {
            str_puts(&one, " ");
            while (i < n && b[i] != '\n') i++;
        } else {
            str_put(&one, b + i++, 1);
        }
    }
    for (size_t i = 0; i < one.len;) {  // then /* ... */
        if (one.p[i] == '/' && i + 1 < one.len && one.p[i + 1] == '*') {
            char *e = strstr(one.p + i + 2, "*/");
            if (e) {
                str_puts(out, " ");
                i = (size_t)(e - one.p) + 2;
                continue;
            }
        }
        str_put(out, one.p + i++, 1);
    }
    free(one.p);
}

static void collapse(Str *out, const char *b, size_t n)
{
    int first = 1;
    for (size_t i = 0; i < n;) {
        while (i < n && isspace((unsigned char)b[i])) i++;
        size_t j = i;
        while (j < n && !isspace((unsigned char)b[j])) j++;
        if (j == i) break;
        if (!first) str_puts(out, " ");
        str_put(out, b + i, j - i);
        first = 0;
        i = j;
    }
}

int cmd_shaders(int argc, char **argv)
{
    if (argc < 2) die("usage: mk shaders outdir src.c...");
    const char *outdir = argv[0];
    Str texts = { 0 };  // NUL-separated, in order
    int ntexts = 0;
    size_t chars = 0;

    for (int a = 1; a < argc; a++) {
        const char *path = argv[a];
        size_t n;
        Str s = { 0 };
        char *src = slurp_text(path, &n);
        str_put(&s, src, n);
        free(src);
        Name *names = NULL;
        int nnames = 0;
        for (;;) {
            char *name, *end;
            size_t nl;
            char *m = find_glsl(s.p, &name, &nl, &end);
            if (!m) break;
            size_t i = (size_t)(end - s.p);
            int depth = 1;
            while (depth) {
                if (i >= s.len) die("%s: unbalanced GLSL( in %.*s", path, (int)nl, name);
                depth += s.p[i] == '(' ? 1 : s.p[i] == ')' ? -1 : 0;
                i++;
            }
            Str nocomment = { 0 }, text = { 0 };
            strip_comments(&nocomment, end, (size_t)(s.p + i - 1 - end));
            if (strchr(nocomment.p ? nocomment.p : "", '#')) die("%s: '#' in shader %.*s", path, (int)nl, name);
            collapse(&text, nocomment.p ? nocomment.p : "", nocomment.len);
            names = xrealloc(names, (size_t)(nnames + 1) * sizeof *names);
            names[nnames].name = xmalloc(nl + 1);
            memcpy(names[nnames].name, name, nl);
            names[nnames].name[nl] = 0;
            names[nnames].idx = ntexts++;
            nnames++;
            str_put(&texts, text.p ? text.p : "", text.len);
            str_put(&texts, "", 1);  // the NUL separator
            chars += text.len;
            free(nocomment.p);
            free(text.p);
            // s = s[:m.start] + 'static const char *NAME;' + s[i + 1:]  (skips the char after the closing paren)
            Str ns = { 0 };
            str_put(&ns, s.p, (size_t)(m - s.p));
            str_printf(&ns, "static const char *%s;", names[nnames - 1].name);
            if (i + 1 < s.len) str_put(&ns, s.p + i + 1, s.len - i - 1);
            free(s.p);
            s = ns;
        }
        const char *base = strrchr(path, '/');
        base = base ? base + 1 : path;
#ifdef _WIN32
        const char *bs = strrchr(base, '\\');
        if (bs) base = bs + 1;
#endif
        Str ctor = { 0 };
        for (int k = 0; k < nnames; k++) str_printf(&ctor, "    %s = shader_get(%d);\n", names[k].name, names[k].idx);
        size_t bl = strlen(base);
        str_printf(&s, "\nconst char *shader_get(int i);\n__attribute__((constructor)) static void shaders_init_%.*s(void)\n{\n%s}\n",
                   (int)(bl >= 2 ? bl - 2 : 0), base, ctor.p ? ctor.p : "");
        Str out = { 0 };
        str_printf(&out, "#line 1 \"%s\"\n", path);
        str_put(&out, s.p, s.len);
        char dst[4096];
        snprintf(dst, sizeof dst, "%s/%s", outdir, base);
        spit(dst, out.p, out.len);
        free(out.p);
        free(ctor.p);
        free(s.p);
        for (int k = 0; k < nnames; k++) free(names[k].name);
        free(names);
    }

    unsigned char *z;
    size_t zn = lz_pack((const unsigned char *)texts.p, texts.len, 3, 1u << 20, &z);
    Str body = { 0 }, o = { 0 };
    csv_body(&body, z, zn, 32);
    str_printf(&o,
               "#include <stdlib.h>\nvoid lzma_unpack(const unsigned char *in, unsigned char *out, int n);\n"
               "static const unsigned char z[] = {\n%s\n};\n\n"
               "const char *shader_get(int i)\n{\n    static char *text;\n    if (!text) {\n"
               "        text = malloc(%llu);\n        lzma_unpack(z, (unsigned char *)text, %llu);\n    }\n"
               "    char *p = text;\n    while (i--) while (*p++) ;\n    return p;\n}\n",
               body.p, (unsigned long long)texts.len, (unsigned long long)texts.len);
    char dst[4096];
    snprintf(dst, sizeof dst, "%s/shaders.c", outdir);
    spit(dst, o.p, o.len);
    printf("shaders: %d programs, %llu chars -> %llu -> %llu bytes\n", ntexts, (unsigned long long)chars, (unsigned long long)texts.len, (unsigned long long)zn);
    return 0;
}
