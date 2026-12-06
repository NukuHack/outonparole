// rasterizes the game's polygon-only SVG into PNG-compressed Windows icons, or into build/game_icon.c.
// usage: gen icon assets/icon.svg out.ico|out.c
#include "common.h"
#include "gen.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { double *xy; int n; unsigned char rgb[3]; } Layer;

static int inside(double x, double y, const Layer *l)
{
    int result = 0;
    for (int i = 0; i < l->n; i++) {
        int j = (i + 1) % l->n;
        double ax = l->xy[2 * i], ay = l->xy[2 * i + 1], bx = l->xy[2 * j], by = l->xy[2 * j + 1];
        if ((ay > y) != (by > y) && x < ax + (bx - ax) * (y - ay) / (by - ay)) result = !result;
    }
    return result;
}

static void be32(Str *s, uint32_t v)
{
    unsigned char b[4] = { (unsigned char)(v >> 24), (unsigned char)(v >> 16), (unsigned char)(v >> 8), (unsigned char)v };
    str_put(s, b, 4);
}

static uint32_t crc32_update(uint32_t c, const unsigned char *d, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        c ^= d[i];
        for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
    }
    return c;
}

static void chunk(Str *out, const char *kind, const unsigned char *d, size_t n)
{
    be32(out, (uint32_t)n);
    str_put(out, kind, 4);
    str_put(out, d, n);
    uint32_t crc = crc32_update(0xFFFFFFFFu, (const unsigned char *)kind, 4);
    crc = ~crc32_update(crc, d, n);
    be32(out, crc);
}

// the value of attribute `name` in the tag that starts at `tag` (up to `end`), copied
static char *attr(const char *tag, const char *end, const char *name)
{
    size_t nl = strlen(name);
    for (const char *p = tag; p + nl + 2 < end; p++) {
        if (strncmp(p, name, nl) || (p > tag && !isspace((unsigned char)p[-1])) || p[nl] != '=') continue;
        char q = p[nl + 1];
        if (q != '"' && q != '\'') continue;
        const char *v = p + nl + 2, *e = memchr(v, q, (size_t)(end - v));
        if (!e) return NULL;
        char *r = xmalloc((size_t)(e - v) + 1);
        memcpy(r, v, (size_t)(e - v));
        r[e - v] = 0;
        return r;
    }
    return NULL;
}

static Layer *read_svg(const char *path, int *count)
{
    size_t n;
    char *t = slurp_text(path, &n);
    Layer *layers = NULL;
    int nl = 0, root = 1;
    for (char *p = t; (p = strchr(p, '<'));) {
        char *e = strchr(p, '>');
        if (!e) break;
        if (p[1] == '/' || p[1] == '?' || p[1] == '!') { p = e + 1; continue; }
        if (root) { root = 0; p = e + 1; continue; }  // the <svg> element itself; its children are the layers
        char *pts = attr(p, e, "points"), *fill = attr(p, e, "fill");
        if (!pts || !fill || fill[0] != '#' || strlen(fill) < 7) die("%s: every shape needs points and a #rrggbb fill", path);
        layers = xrealloc(layers, (size_t)(nl + 1) * sizeof *layers);
        Layer *l = &layers[nl++];
        l->xy = NULL;
        l->n = 0;
        for (char *q = pts; *q;) {
            while (*q && isspace((unsigned char)*q)) q++;
            if (!*q) break;
            char *end;
            double x = strtod(q, &end);
            if (*end != ',') die("%s: bad point list", path);
            double y = strtod(end + 1, &end);
            l->xy = xrealloc(l->xy, (size_t)(l->n + 1) * 2 * sizeof(double));
            l->xy[2 * l->n] = x;
            l->xy[2 * l->n + 1] = y;
            l->n++;
            q = end;
        }
        unsigned v;
        if (sscanf(fill + 1, "%6x", &v) != 1) die("%s: bad fill", path);
        l->rgb[0] = (unsigned char)(v >> 16);
        l->rgb[1] = (unsigned char)(v >> 8);
        l->rgb[2] = (unsigned char)v;
        free(pts);
        free(fill);
        p = e + 1;
    }
    free(t);
    *count = nl;
    return layers;
}

// zlib stream of uncompressed (stored) deflate blocks: no zlib needed, and the icons are a few KB either way
static unsigned char *zlib_stored(const char *d, size_t n, size_t *outn)
{
    size_t blocks = n / 65535 + 1;
    unsigned char *o = xmalloc(2 + n + blocks * 5 + 4), *w = o;
    uint32_t a = 1, b = 0;
    *w++ = 0x78; *w++ = 0x01;
    for (size_t i = 0, left = n; i < blocks; i++) {
        size_t len = left > 65535 ? 65535 : left;
        *w++ = i == blocks - 1;
        *w++ = (unsigned char)len; *w++ = (unsigned char)(len >> 8);
        *w++ = (unsigned char)~len; *w++ = (unsigned char)(~len >> 8);
        memcpy(w, d + (n - left), len);
        w += len;
        left -= len;
    }
    for (size_t i = 0; i < n; i++) { a = (a + (unsigned char)d[i]) % 65521; b = (b + a) % 65521; }
    uint32_t ad = b << 16 | a;
    *w++ = (unsigned char)(ad >> 24); *w++ = (unsigned char)(ad >> 16); *w++ = (unsigned char)(ad >> 8); *w++ = (unsigned char)ad;
    *outn = (size_t)(w - o);
    return o;
}

static void png_for(Str *png, const Layer *layers, int nl, int size)
{
    Str px = { 0 };
    for (int y = 0; y < size; y++) {
        str_put(&px, "", 1);  // filter byte 0
        for (int x = 0; x < size; x++) {
            int rgb[3] = { 0, 0, 0 }, covered = 0;
            static const double s[2] = { 0.25, 0.75 };
            for (int sy = 0; sy < 2; sy++)
                for (int sx = 0; sx < 2; sx++)
                    for (int k = nl - 1; k >= 0; k--)
                        if (inside((x + s[sx]) * 32 / size, (y + s[sy]) * 32 / size, &layers[k])) {
                            covered++;
                            for (int i = 0; i < 3; i++) rgb[i] += layers[k].rgb[i];
                            break;
                        }
            int div = covered > 1 ? covered : 1;
            unsigned char px4[4] = { (unsigned char)(rgb[0] / div), (unsigned char)(rgb[1] / div),
                                     (unsigned char)(rgb[2] / div), (unsigned char)(covered * 255 / 4) };
            str_put(&px, px4, 4);
        }
    }
    size_t zl;
    unsigned char *z = zlib_stored(px.p, px.len, &zl);
    str_put(png, "\x89PNG\r\n\x1a\n", 8);
    unsigned char ihdr[13] = { 0, 0, 0, 0, 0, 0, 0, 0, 8, 6, 0, 0, 0 };
    ihdr[2] = (unsigned char)(size >> 8); ihdr[3] = (unsigned char)size;
    ihdr[6] = (unsigned char)(size >> 8); ihdr[7] = (unsigned char)size;
    chunk(png, "IHDR", ihdr, 13);
    chunk(png, "IDAT", z, zl);
    chunk(png, "IEND", (const unsigned char *)"", 0);
    free(z);
    free(px.p);
}

static void le16(Str *s, unsigned v) { unsigned char b[2] = { (unsigned char)v, (unsigned char)(v >> 8) }; str_put(s, b, 2); }
static void le32(Str *s, unsigned v) { le16(s, v & 0xFFFF); le16(s, v >> 16); }

int cmd_icon(int argc, char **argv)
{
    if (argc != 2) die("usage: gen icon <icon.svg> <out.ico|out.c>");
    const char *output = argv[1];
    size_t ol = strlen(output);
    int as_c = ol > 2 && !strcmp(output + ol - 2, ".c");
    int nl;
    Layer *layers = read_svg(argv[0], &nl);
    static const int sizes[3] = { 16, 32, 48 };
    Str dir = { 0 }, payload = { 0 };
    le16(&dir, 0); le16(&dir, 1); le16(&dir, 3);
    for (int i = 0; i < 3; i++) {
        int size = sizes[i];
        Str png = { 0 };
        png_for(&png, layers, nl, size);
        if (as_c) {
            if (size != 32) { free(png.p); continue; }
            Str body = { 0 }, o = { 0 };
            for (size_t k = 0; k < png.len; k++) str_printf(&body, k ? ",%u" : "%u", (unsigned char)png.p[k]);
            str_printf(&o, "#include \"game.h\"\nvoid game_icon(void) {\nstatic const unsigned char png[] = {%s};\n"
                           "Image icon = LoadImageFromMemory(\".png\", png, sizeof png);\n"
                           "if (icon.data) { SetWindowIcon(icon); UnloadImage(icon); }\n}\n", body.p);
            spit(output, o.p, o.len);
            return 0;
        }
        unsigned char e[4] = { (unsigned char)size, (unsigned char)size, 0, 0 };
        str_put(&dir, e, 4);
        le16(&dir, 1); le16(&dir, 32);
        le32(&dir, (unsigned)png.len);
        le32(&dir, 6 + 16 * 3 + (unsigned)payload.len);
        str_put(&payload, png.p, png.len);
        free(png.p);
    }
    str_put(&dir, payload.p ? payload.p : "", payload.len);
    spit(output, dir.p, dir.len);
    return 0;
}
