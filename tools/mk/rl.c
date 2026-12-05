// builds a trimmed static raylib for one target: mk rl mac|win|linux|linuxtest   (run from the repository root)
// raylib's source (raw/raylib) is copied to build/rl-TARGET/src, shrunk (gamepad database, GL loader, error strings,
// image resizing), then compiled with the target's toolchain into build/rl-TARGET/libraylib.a.
// env: WIN_GCC, WIN_AR, WIN_RAYLIB_LTO (windows), LINUX_TOOLCHAIN=gcc|clang (linux)
#include "common.h"
#include "mk.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <process.h>
#include <direct.h>
#else
#include <unistd.h>
#endif

// replace every occurrence of `old` in the file with `repl`; returns how many were replaced
static int patch_file(const char *path, const char *old, const char *repl)
{
    size_t n, ol = strlen(old);
    char *t = slurp_text(path, &n), *p = t, *q;
    Str o = { 0 };
    int count = 0;
    while ((q = strstr(p, old))) {
        str_put(&o, p, (size_t)(q - p));
        str_puts(&o, repl);
        p = q + ol;
        count++;
    }
    str_puts(&o, p);
    if (count) spit(path, o.p, o.len);
    free(o.p);
    free(t);
    return count;
}

static const char *env_or(const char *name, const char *dflt)
{
    const char *v = getenv(name);
    return v ? v : dflt;   // set-but-empty counts, like ${NAME-default}
}

int cmd_rl(int argc, char **argv)
{
    if (argc != 1) die("usage: mk rl mac|win|linux|linuxtest");
    const char *T = argv[0];
    if (!file_exists("raw/raylib/src/raylib.h"))
        die("Missing raylib source. Place the raylib checkout under raw/raylib.");

    const char *opt = "-Os", *lto = "-flto", *ds = "-fdata-sections";
    const char *cc, *ar, *extra = "", *glfwx = "";
    char cc_buf[512], ar_buf[512], extra_buf[128];
    if (!strcmp(T, "mac")) {
        cc = "clang -arch arm64 -mmacosx-version-min=12.0"; ar = "ar"; opt = "-Oz"; glfwx = "-x objective-c";
    } else if (!strcmp(T, "win")) {
        ds = "";   // mingw puts zero-init data in .data with -fdata-sections: 6 MB of exe
        snprintf(cc_buf, sizeof cc_buf, "%s", env_or("WIN_GCC", "x86_64-w64-mingw32-gcc"));
        snprintf(ar_buf, sizeof ar_buf, "%s", env_or("WIN_AR", "x86_64-w64-mingw32-gcc-ar"));
        cc = cc_buf; ar = ar_buf;
        lto = env_or("WIN_RAYLIB_LTO", "-flto");
        extra = "-DUNICODE";
    } else if (!strcmp(T, "linux")) {
        // LINUX_TOOLCHAIN=clang|gcc; default: clang+lld when installed, else plain gcc
        const char *tc = getenv("LINUX_TOOLCHAIN");
        if (!tc || !*tc) {
            char *a = find_in_path("clang"), *b = find_in_path("ld.lld"), *c = find_in_path("llvm-ar");
            tc = a && b && c ? "clang" : "gcc";
        }
        if (!strcmp(tc, "clang")) { cc = "clang -fno-pie"; ar = "llvm-ar"; opt = "-Oz"; }   // clang+lld lto gives the smallest elf
        else { cc = "gcc -fno-pie"; ar = "gcc-ar"; }
        snprintf(extra_buf, sizeof extra_buf, "-D_GLFW_X11");
        extra = extra_buf;
    } else if (!strcmp(T, "linuxtest")) {
        cc = "gcc -fno-pie"; ar = "gcc-ar"; extra = "-D_GLFW_X11";
    } else {
        die("usage: mk rl mac|win|linux|linuxtest");
    }

    char out[256], src[300], p[512];
    snprintf(out, sizeof out, "build/rl-%s", T);
    snprintf(src, sizeof src, "%s/src", out);
    rm_rf(src);
    make_dirs(src);
    copy_tree("raw/raylib/src", src);

    char *glfw_dir[2] = { NULL, NULL };
    Str d = { 0 };
    str_printf(&d, "%s/external/glfw/src", src);
    glfw_dir[0] = d.p;
    char *a1[2] = { (char *)T, glfw_dir[0] };
    cmd_glfwmap(2, a1);
    char *a2[2] = { src, "build/gl.used" };
    cmd_gladtrim(2, a2);

    // trace logging is off anyway, so glfw's ~100 error strings go too
    snprintf(p, sizeof p, "%s/internal.h", glfw_dir[0]);
    {
        size_t n;
        char *t = slurp_text(p, &n);
        Str o = { 0 };
        str_put(&o, t, n);
        str_puts(&o, "#define _glfwInputError(...) ((void)0)\n");
        spit(p, o.p, o.len);
    }
    snprintf(p, sizeof p, "%s/init.c", glfw_dir[0]);
    patch_file(p, "\nvoid _glfwInputError(int code, const char* format, ...)\n",
               "\n#undef _glfwInputError\nvoid _glfwInputError(int code, const char* format, ...)\n");
    // the game never scales an image (ImageDraw is 1:1), so stb_image_resize (450 KB of source) becomes a nearest-neighbour stub
    snprintf(p, sizeof p, "%s/rtextures.c", src);
    patch_file(p, "#include \"external/stb_image_resize2.h\"",
        "typedef int stbir_pixel_layout;\n"
        "static void stbir_resize_uint8_linear(const unsigned char *in, int iw, int ih, int is, unsigned char *out, int ow, int oh, int os, int ch)\n"
        "{\n"
        "    for (int y = 0; y < oh; y++) for (int x = 0; x < ow; x++) for (int c = 0; c < ch; c++)\n"
        "        out[(y * ow + x) * ch + c] = in[((long)y * ih / oh * iw + (long)x * iw / ow) * ch + c];\n"
        "}");

    static const char features[] =
        "-DSUPPORT_FILEFORMAT_OBJ=0 -DSUPPORT_FILEFORMAT_MTL=0 -DSUPPORT_FILEFORMAT_IQM=0 -DSUPPORT_FILEFORMAT_GLTF=0 "
        "-DSUPPORT_FILEFORMAT_VOX=0 -DSUPPORT_FILEFORMAT_M3D=0 -DSUPPORT_MESH_GENERATION=0 -DSUPPORT_TRACELOG=0 "
        "-DSUPPORT_CAMERA_SYSTEM=0 -DSUPPORT_GESTURES_SYSTEM=0 "
        "-DSUPPORT_RPRAND_GENERATOR=0 -DSUPPORT_MOUSE_GESTURES=0 -DSUPPORT_SSH_KEYBOARD_RPI=0 -DSUPPORT_SCREEN_CAPTURE=0 "
        "-DSUPPORT_AUTOMATION_EVENTS=0 -DSUPPORT_CLIPBOARD_IMAGE=0 "
        "-DSUPPORT_FILEFORMAT_BMP=0 -DSUPPORT_FILEFORMAT_GIF=0 -DSUPPORT_FILEFORMAT_QOI=0 "
        "-DSUPPORT_FILEFORMAT_DDS=0 -DSUPPORT_FILEFORMAT_TTF=0 -DSUPPORT_FILEFORMAT_FNT=0 "
        "-DSUPPORT_FILEFORMAT_WAV=0 -DSUPPORT_FILEFORMAT_MP3=0 -DSUPPORT_FILEFORMAT_QOA=0 -DSUPPORT_FILEFORMAT_XM=0 "
        "-DSUPPORT_FILEFORMAT_MOD=0 -DSUPPORT_FILEFORMAT_FLAC=0";

    Str common = { 0 };
    str_printf(&common, "-std=gnu11 %s %s -ffunction-sections %s -fno-unwind-tables -fno-asynchronous-unwind-tables "
                        "-DNDEBUG -fno-stack-protector -fno-strict-aliasing -w -DPLATFORM_DESKTOP_GLFW -DGRAPHICS_API_OPENGL_33 "
                        "-D_DEFAULT_SOURCE -I%s -I%s/external/glfw/include %s", opt, lto, ds, src, src, features);

    static const char *const mods[6] = { "rcore", "rmodels", "rshapes", "rtextures", "rtext", "rglfw" };
    char *cmds[6];
    for (int i = 0; i < 6; i++) {
        Str c = { 0 };
        int glfw = i == 5;
        str_printf(&c, "%s %s %s %s%s -c %s/%s.c -o %s/%s.o", cc, common.p, extra, glfw ? glfwx : "",
                   glfw ? " -U_GNU_SOURCE" : "", src, mods[i], out, mods[i]);
        cmds[i] = c.p;
    }
    for (int i = 0; i < 6; i++) { snprintf(p, sizeof p, "%s/%s.o", out, mods[i]); remove(p); }
    if (run_parallel(cmds, 6)) return 1;
    snprintf(p, sizeof p, "%s/libraylib.a", out);
    remove(p);
    Str a = { 0 };
    str_printf(&a, "%s rcs %s", ar, p);
    for (int i = 0; i < 6; i++) str_printf(&a, " %s/%s.o", out, mods[i]);
    if (run_shell(a.p)) return 1;
    struct stat st;
    if (!stat(p, &st)) printf("%s: %lld bytes\n", p, (long long)st.st_size);
    return 0;
}

// run the linux test build under a virtual display: mk xrun --script runs/x.txt --shots runs/x ...
int cmd_xrun(int argc, char **argv)
{
    char cwd[4096];
    if (!getcwd(cwd, sizeof cwd)) die("cannot read the working directory");
    char vol[4200];
    snprintf(vol, sizeof vol, "%s:/w", cwd);
    char **a = xmalloc((size_t)(argc + 20) * sizeof *a);
    int n = 0;
    a[n++] = "docker"; a[n++] = "run"; a[n++] = "--rm"; a[n++] = "-v"; a[n++] = vol; a[n++] = "-w"; a[n++] = "/w";
    a[n++] = "-e"; a[n++] = "LIBGL_ALWAYS_SOFTWARE=1"; a[n++] = "oop-test";
    a[n++] = "xvfb-run"; a[n++] = "-a"; a[n++] = "-s"; a[n++] = "-screen 0 1920x1080x24";
    a[n++] = "./build/oop-test"; a[n++] = "--fast";
    for (int i = 0; i < argc; i++) a[n++] = argv[i];
    a[n] = NULL;
#ifdef _WIN32
    return (int)_spawnvp(_P_WAIT, "docker", (const char *const *)a);
#else
    execvp("docker", a);
    die("cannot run docker");
#endif
}
