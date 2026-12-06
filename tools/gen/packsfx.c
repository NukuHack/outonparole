// embeds assets/sfx/*.ogg into build/sfx.c, one array per clip. the game decodes them with stb_vorbis at start-up.
// name.ogg, name_2.ogg ... are variants of the sound whose name matches the S_* enum in game.h.
// usage: gen pack-sfx   (run from the repository root)
#include "common.h"
#include "gen.h"
#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <process.h>
#define POPEN _popen
#define PCLOSE _pclose
#define GETPID _getpid
#else
#include <unistd.h>
#define POPEN popen
#define PCLOSE pclose
#define GETPID getpid
#endif


static int cmp_str(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

// ---- --ffmpeg: all clips of a bank decoded, joined and re-encoded as one vorbis stream (a header costs ~3 KB per file)
enum { SR = 32000, GAP = 256, VSR = 16000 };
#define SFX_Q "0.5"
#define VOICE_Q "0"

static const char *ffmpeg(void)
{
    const char *e = getenv("FFMPEG");
    if (e && *e) return e;
    // homebrew's plain ffmpeg has no libvorbis; ffmpeg-full (keg-only) does
    return file_exists("/opt/homebrew/opt/ffmpeg-full/bin/ffmpeg") ? "/opt/homebrew/opt/ffmpeg-full/bin/ffmpeg" : "ffmpeg";
}

static void quote(Str *s, const char *a)
{
#ifdef _WIN32
    str_printf(s, " \"%s\"", a);
#else
    str_puts(s, " '");
    for (; *a; a++) { if (*a == '\'') str_puts(s, "'\\''"); else str_put(s, a, 1); }
    str_puts(s, "'");
#endif
}

// runs the command and returns everything it wrote to stdout
static unsigned char *run_capture(const char *cmd, size_t *n)
{
    FILE *p = POPEN(cmd, "r");
    if (!p) die("cannot run ffmpeg");
    size_t cap = 1 << 20, len = 0;
    unsigned char *b = xmalloc(cap);
    for (;;) {
        if (len == cap) b = xrealloc(b, cap *= 2);
        size_t got = fread(b + len, 1, cap - len, p);
        if (!got) break;
        len += got;
    }
    if (PCLOSE(p)) die("ffmpeg failed: %s", cmd);
    *n = len;
    return b;
}

typedef struct { unsigned char *ogg; size_t ogg_len; int *offsets, *starts; int noffsets, nstarts; long pcm_len; } Stream;

static Stream stream(char **group, int ngroup, int sr, const char *q, const char *cut)
{
    Str pcm = { 0 };
    Stream st = { 0 };
    st.offsets = xmalloc((size_t)(ngroup + 1) * sizeof(int));
    st.starts = xmalloc(4096 * sizeof(int));
    for (int g = 0; g < ngroup; g++) {
        char **files = xmalloc(64 * sizeof(char *));
        int nf = 0, plen = (int)strlen(group[g]);
        char path[4096];
        snprintf(path, sizeof path, "assets/sfx/%s.ogg", group[g]);
        files[nf++] = xstrdup(path);
        DIR *d = opendir("assets/sfx");
        if (!d) die("cannot open assets/sfx");
        char **vars = xmalloc(64 * sizeof(char *));
        int nv = 0;
        for (struct dirent *e; (e = readdir(d));) {   // name_[0-9].ogg
            const char *f = e->d_name;
            if (!strncmp(f, group[g], (size_t)plen) && f[plen] == '_' && isdigit((unsigned char)f[plen + 1]) &&
                !strcmp(f + plen + 2, ".ogg")) {
                snprintf(path, sizeof path, "assets/sfx/%s", f);
                vars[nv++] = xstrdup(path);
            }
        }
        closedir(d);
        qsort(vars, (size_t)nv, sizeof *vars, cmp_str);
        for (int i = 0; i < nv; i++) files[nf++] = vars[i];
        st.offsets[st.noffsets++] = st.nstarts;
        for (int i = 0; i < nf; i++) {
            if (!file_exists(files[i])) die("missing %s", files[i]);
            Str cmd = { 0 };
            char num[16];
            str_puts(&cmd, ffmpeg());
            str_puts(&cmd, " -nostdin -v error -i");
            quote(&cmd, files[i]);
            snprintf(num, sizeof num, "%d", sr);
            str_printf(&cmd, " -ac 1 -ar %s -f s16le -", num);
            size_t n;
            unsigned char *raw = run_capture(cmd.p, &n);
            if (st.nstarts >= 4000) die("too many clips");
            st.starts[st.nstarts++] = (int)(pcm.len / 2);
            str_put(&pcm, raw, n);
            char *zeros = xmalloc(GAP * 2);
            memset(zeros, 0, GAP * 2);
            str_put(&pcm, zeros, GAP * 2);
            free(zeros);
            free(raw);
            free(cmd.p);
            free(files[i]);
        }
        free(files);
        free(vars);
    }
    st.starts[st.nstarts++] = (int)(pcm.len / 2);
    st.pcm_len = (long)(pcm.len / 2);

    // encode: the PCM goes through a file so ffmpeg can own its stdin and stdout
    make_dirs("build");
    char tmp[256];
    snprintf(tmp, sizeof tmp, "build/.sfx-%ld.pcm", (long)GETPID());
    spit(tmp, pcm.p ? pcm.p : "", pcm.len);
    Str cmd = { 0 };
    str_printf(&cmd, "%s -nostdin -v error -f s16le -ar %d -ac 1 -i", ffmpeg(), sr);
    quote(&cmd, tmp);
    str_printf(&cmd, " -c:a libvorbis -q:a %s%s%s -fflags +bitexact -f ogg -", q, cut ? " " : "", cut ? cut : "");
    st.ogg = run_capture(cmd.p, &st.ogg_len);
    remove(tmp);
    free(cmd.p);
    free(pcm.p);
    return st;
}

static void arr_u8(Str *o, const char *name, const unsigned char *v, size_t n)
{
    str_printf(o, "const unsigned char %s[] = {\n", name);
    for (size_t i = 0; i < n; i += 16) {
        str_puts(o, "    ");
        for (size_t j = i; j < i + 16 && j < n; j++) str_printf(o, j > i ? ", %u" : "%u", v[j]);
        str_puts(o, ",\n");
    }
    str_puts(o, "};\n");
}

static void arr_int(Str *o, const char *name, const int *v, int n)
{
    str_printf(o, "const int %s[] = {\n", name);
    for (int i = 0; i < n; i += 16) {
        str_puts(o, "    ");
        for (int j = i; j < i + 16 && j < n; j++) str_printf(o, j > i ? ", %d" : "%d", v[j]);
        str_puts(o, ",\n");
    }
    str_puts(o, "};\n");
}

static int pack_joined(void)
{
    // the sound names, from `enum { S_PISTOL, ... S_COUNT }` in game.h, minus the S_ prefix
    size_t n;
    char *h = slurp_text("src/game.h", &n), *group = NULL;
    for (char *p = h; (p = strstr(p, "enum {"));) {
        char *q = p + 6;
        while (isspace((unsigned char)*q)) q++;
        if (!strncmp(q, "S_PISTOL", 8)) { group = q; break; }
        p++;
    }
    char *end = group ? strstr(group, "S_COUNT") : NULL;
    if (!end) die("src/game.h: cannot find the S_* sound enum");
    *end = 0;
    char *names[256];
    int nn = 0;
    for (char *tok = group, *next; tok; tok = next) {
        next = strchr(tok, ',');
        if (next) *next++ = 0;
        while (*tok && isspace((unsigned char)*tok)) tok++;
        char *e = tok + strlen(tok);
        while (e > tok && isspace((unsigned char)e[-1])) *--e = 0;
        if (!*tok) continue;
        if (nn >= 256) die("too many sounds");
        names[nn] = xstrdup(tok + 2);
        for (char *c = names[nn]; *c; c++) *c = (char)tolower((unsigned char)*c);
        nn++;
    }
    char *plain[256], *voice[256];
    int np = 0, nv = 0;
    for (int i = 0; i < nn; i++) {
        if (!strncmp(names[i], "v_", 2)) voice[nv++] = names[i]; else plain[np++] = names[i];
    }

    // the voice lines (v_*) are a second stream: speech at 16 kHz and a very low quality is a third of the size
    Stream s = stream(plain, np, SR, SFX_Q, NULL);
    Stream v = stream(voice, nv, VSR, VOICE_Q, "-cutoff 3700");
    int nplain = s.nstarts - 1;
    int *offsets = xmalloc((size_t)(s.noffsets + v.noffsets + 1) * sizeof(int)), no = 0;
    for (int i = 0; i < s.noffsets; i++) offsets[no++] = s.offsets[i];
    for (int i = 0; i < v.noffsets; i++) offsets[no++] = nplain + v.offsets[i];
    offsets[no++] = nplain + v.nstarts - 1;

    Str o = { 0 };
    str_puts(&o, "// generated by tools/gen (pack-sfx --ffmpeg)\n");
    arr_u8(&o, "sfx_blob", s.ogg, s.ogg_len);
    str_printf(&o, "const int sfx_blob_len = %llu;\n", (unsigned long long)s.ogg_len);
    str_printf(&o, "const int sfx_rate = %d;\n", SR);
    arr_int(&o, "sfx_offsets", offsets, no);        // clips of sound i are sfx_offsets[i] .. sfx_offsets[i + 1]
    arr_int(&o, "sfx_clip_start", s.starts, s.nstarts);   // sample index of each clip in the decoded stream
    arr_u8(&o, "voice_blob", v.ogg, v.ogg_len);
    str_printf(&o, "const int voice_blob_len = %llu;\nconst int voice_rate = %d;\nconst int sfx_plain = %d;\n", (unsigned long long)v.ogg_len, VSR, nplain);
    arr_int(&o, "voice_clip_start", v.starts, v.nstarts);   // same, for the voice stream; clips follow the plain ones
    str_printf(&o, "const unsigned char *const sfx_clip_data[] = {0};\nconst int sfx_clip_size[] = {0};\nconst int sfx_clips = %d;\n", nplain + v.nstarts - 1);
    make_dirs("build");
    spit("build/sfx.c", o.p, o.len);

    // the S_* order puts the voice lines last, so offsets line up with the names
    for (int i = 0; i < nn; i++) printf("%-12s %d clip(s)\n", names[i], offsets[i + 1] - offsets[i]);
    printf("sfx: %d clips, %.1f s, %llu bytes\n", nplain, (double)s.starts[s.nstarts - 1] / SR, (unsigned long long)s.ogg_len);
    printf("voice: %d clips, %.1f s, %llu bytes\n", v.nstarts - 1, (double)v.pcm_len / VSR, (unsigned long long)v.ogg_len);
    return 0;
}

// ---- default: every .ogg embedded as it is

typedef struct { char **files; int n; int *offsets, noffsets; } Group;

// every file of the sounds in `names`: name.ogg first, then name_N.ogg in order
static Group collect(char **names, int nnames)
{
    Group g = { xmalloc(4096 * sizeof(char *)), 0, xmalloc((size_t)(nnames + 1) * sizeof(int)), 0 };
    for (int i = 0; i < nnames; i++) {
        int plen = (int)strlen(names[i]);
        char path[4096], *vars[64];
        int nv = 0;
        snprintf(path, sizeof path, "assets/sfx/%s.ogg", names[i]);
        if (!file_exists(path)) die("missing %s", path);
        g.offsets[g.noffsets++] = g.n;
        g.files[g.n++] = xstrdup(path);
        DIR *d = opendir("assets/sfx");
        if (!d) die("cannot open assets/sfx");
        for (struct dirent *e; (e = readdir(d));) {   // name_[0-9].ogg
            const char *f = e->d_name;
            if (!strncmp(f, names[i], (size_t)plen) && f[plen] == '_' && isdigit((unsigned char)f[plen + 1]) &&
                !strcmp(f + plen + 2, ".ogg") && nv < 64) {
                snprintf(path, sizeof path, "assets/sfx/%s", f);
                vars[nv++] = xstrdup(path);
            }
        }
        closedir(d);
        qsort(vars, (size_t)nv, sizeof *vars, cmp_str);
        for (int k = 0; k < nv; k++) g.files[g.n++] = vars[k];
    }
    return g;
}

int cmd_pack_sfx(int argc, char **argv)
{
    if (argc == 1 && !strcmp(argv[0], "--ffmpeg")) return pack_joined();
    if (argc) die("usage: gen pack-sfx [--ffmpeg]");
    // the sound names, from `enum { S_PISTOL, ... S_COUNT }` in game.h, minus the S_ prefix
    size_t n;
    char *h = slurp_text("src/game.h", &n), *group = NULL;
    for (char *p = h; (p = strstr(p, "enum {"));) {
        char *q = p + 6;
        while (isspace((unsigned char)*q)) q++;
        if (!strncmp(q, "S_PISTOL", 8)) { group = q; break; }
        p++;
    }
    char *end = group ? strstr(group, "S_COUNT") : NULL;
    if (!end) die("src/game.h: cannot find the S_* sound enum");
    *end = 0;
    char *names[256];
    int nn = 0;
    for (char *tok = group, *next; tok; tok = next) {
        next = strchr(tok, ',');
        if (next) *next++ = 0;
        while (*tok && isspace((unsigned char)*tok)) tok++;
        char *e = tok + strlen(tok);
        while (e > tok && isspace((unsigned char)e[-1])) *--e = 0;
        if (!*tok) continue;
        if (nn >= 256) die("too many sounds");
        names[nn] = xstrdup(tok + 2);
        for (char *c = names[nn]; *c; c++) *c = (char)tolower((unsigned char)*c);
        nn++;
    }
    // voice lines (v_*) are a second bank: the S_* order puts them last, and they play at a lower rate
    char *plain[256], *voice[256];
    int np = 0, nv = 0;
    for (int i = 0; i < nn; i++) {
        if (!strncmp(names[i], "v_", 2)) voice[nv++] = names[i]; else plain[np++] = names[i];
    }
    Group a = collect(plain, np), b = collect(voice, nv);

    Str o = { 0 };
    str_puts(&o, "// generated by tools/gen (pack-sfx)\n");
    int total = a.n + b.n;
    size_t bytes = 0;
    for (int i = 0; i < total; i++) {
        const char *file = i < a.n ? a.files[i] : b.files[i - a.n];
        size_t len;
        unsigned char *d = slurp(file, &len);
        str_printf(&o, "static const unsigned char clip%d[] = {\n", i);
        csv_body(&o, d, len, 24);
        str_puts(&o, "};\n");
        free(d);
        bytes += len;
    }
    str_puts(&o, "const unsigned char *const sfx_clip_data[] = {");
    for (int i = 0; i < total; i++) str_printf(&o, "%sclip%d", i ? ", " : "", i);
    str_puts(&o, "};\nconst int sfx_clip_size[] = {");
    for (int i = 0; i < total; i++) str_printf(&o, "%ssizeof clip%d", i ? ", " : "", i);
    str_printf(&o, "};\nconst int sfx_rate = %d, voice_rate = %d, sfx_plain = %d, sfx_clips = %d;\n", SR, VSR, a.n, total);
    str_puts(&o, "// clips of sound i are sfx_offsets[i] .. sfx_offsets[i + 1]\nconst int sfx_offsets[] = {");
    for (int i = 0; i < a.noffsets; i++) str_printf(&o, "%s%d", i ? ", " : "", a.offsets[i]);
    for (int i = 0; i < b.noffsets; i++) str_printf(&o, ", %d", a.n + b.offsets[i]);
    str_printf(&o, ", %d};\n", total);
    str_puts(&o, "const unsigned char sfx_blob[1] = {0}, voice_blob[1] = {0};\nconst int sfx_blob_len = 0, voice_blob_len = 0, sfx_clip_start[1] = {0}, voice_clip_start[1] = {0};\n");
    make_dirs("build");
    spit("build/sfx.c", o.p, o.len);
    printf("sfx: %d sounds, %d clips, %llu bytes of ogg\n", nn, total, (unsigned long long)bytes);
    return 0;
}
