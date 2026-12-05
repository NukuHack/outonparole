// shrinks GLFW's gamepad database in a build copy of raylib: keeps this platform's entries, lzma-packed,
// and patches _glfwInitGamepadMappings to unpack them. usage: mk glfwmap mac|win|linux|linuxtest <glfw/src dir>
#include "common.h"
#include "mk.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int cmd_glfwmap(int argc, char **argv)
{
    if (argc != 2) die("usage: mk glfwmap mac|win|linux <glfw/src dir>");
    const char *target = argv[0], *d = argv[1];
    char tgt[16];
    snprintf(tgt, sizeof tgt, "%s", target);
    size_t tl = strlen(tgt);
    if (tl > 4 && !strcmp(tgt + tl - 4, "test")) tgt[tl - 4] = 0;
    const char *guard = !strcmp(tgt, "mac") ? "_GLFW_COCOA" : !strcmp(tgt, "win") ? "_GLFW_WIN32"
                      : !strcmp(tgt, "linux") ? "GLFW_BUILD_LINUX_JOYSTICK" : NULL;
    if (!guard) die("unknown target %s", target);

    char path[4096];
    snprintf(path, sizeof path, "%s/mappings.h", d);
    size_t n;
    char *text = slurp_text(path, &n);
    char start[128], stop[128];
    snprintf(start, sizeof start, "#if defined(%s)\n", guard);
    snprintf(stop, sizeof stop, "#endif // %s", guard);
    char *a = strstr(text, start);
    if (!a) die("%s: no %s block", path, guard);
    a += strlen(start);
    char *b = strstr(a, stop);
    if (!b) die("%s: block %s is not closed", path, guard);

    Str raw = { 0 };
    int entries = 0;
    for (char *l = a; l < b;) {
        char *e = memchr(l, '\n', (size_t)(b - l));
        if (!e) e = b;
        char *s = l, *t = e;  // strip, then the trailing commas
        while (s < t && (*s == ' ' || *s == '\t' || *s == '\r')) s++;
        while (t > s && (t[-1] == ' ' || t[-1] == '\t' || t[-1] == '\r')) t--;
        if (s < t && *s == '"') {
            while (t > s && t[-1] == ',') t--;
            if (t - s < 2 || t[-1] != '"') die("%s: cannot read mapping line", path);
            str_put(&raw, s + 1, (size_t)(t - s - 2));
            str_puts(&raw, "\n");
            entries++;
        }
        l = e + 1;
    }

    unsigned char *z;
    size_t zn = lz_pack((const unsigned char *)raw.p, raw.len, 3, 1u << 20, &z);
    Str body = { 0 }, o = { 0 };
    csv_body(&body, z, zn, 32);
    str_printf(&o, "static const int mapLen = %llu;\nstatic const unsigned char mapZ[] = {\n%s\n};\n", (unsigned long long)raw.len, body.p);
    spit(path, o.p, o.len);

    snprintf(path, sizeof path, "%s/input.c", d);
    char *src = slurp_text(path, &n);
    char *ia = strstr(src, "void _glfwInitGamepadMappings(void)");
    char *ib = ia ? strstr(src, "// Returns an available joystick object") : NULL;
    if (!ia || !ib) die("%s: cannot find _glfwInitGamepadMappings", path);
    Str out = { 0 };
    str_put(&out, src, (size_t)(ia - src));
    str_puts(&out,
        "extern void lzma_unpack(const unsigned char *in, unsigned char *out, int n);\n"
        "\n"
        "void _glfwInitGamepadMappings(void)\n"
        "{\n"
        "    char* text = _glfw_calloc(mapLen + 1, 1);\n"
        "    int i, n = 0;\n"
        "    lzma_unpack(mapZ, (unsigned char*) text, mapLen);\n"
        "    for (i = 0;  i < mapLen;  i++)\n"
        "        if (text[i] == '\\n') n++;\n"
        "    _glfw.mappings = _glfw_calloc(n, sizeof(_GLFWmapping));\n"
        "    for (i = 0;  i < mapLen;  )\n"
        "    {\n"
        "        char* line = text + i;\n"
        "        while (text[i] != '\\n') i++;\n"
        "        text[i++] = 0;\n"
        "        if (parseMapping(&_glfw.mappings[_glfw.mappingCount], line))\n"
        "            _glfw.mappingCount++;\n"
        "    }\n"
        "    _glfw_free(text);\n"
        "}\n"
        "\n");
    str_put(&out, ib, strlen(ib));
    spit(path, out.p, out.len);
    printf("gamepad db: %d entries, %llu -> %llu bytes\n", entries, (unsigned long long)raw.len, (unsigned long long)zn);
    return 0;
}
