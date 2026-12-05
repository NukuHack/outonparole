// Native Linux (x86-64) build, no Docker. Needs only a C compiler to start:
//   cc -o build/build-linux tools/build-linux.c && build/build-linux [--placeholders] [--run]
// run it from the repository root.
//   --placeholders  skip the model download and use simple box models
//   --run           start the game after building
// Output: dist/OutOnParole-linux. Env: LINUX_TOOLCHAIN=gcc|clang, WASM_URL, FFMPEG
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <unistd.h>

static char missing[1024], apt[1024], dnf[1024], pac[1024];

static int have(const char *cmd)
{
    const char *path = getenv("PATH");
    if (!path) return 0;
    char *copy = strdup(path);
    int found = 0;
    for (char *dir = strtok(copy, ":"); dir && !found; dir = strtok(NULL, ":")) {
        char full[4096];
        snprintf(full, sizeof full, "%s/%s", dir, cmd);
        struct stat st;
        found = !stat(full, &st) && S_ISREG(st.st_mode) && !access(full, X_OK);
    }
    free(copy);
    return found;
}

static void note(const char *what, const char *a, const char *d, const char *p)
{
    snprintf(missing + strlen(missing), sizeof missing - strlen(missing), " %s", what);
    snprintf(apt + strlen(apt), sizeof apt - strlen(apt), " %s", a);
    snprintf(dnf + strlen(dnf), sizeof dnf - strlen(dnf), " %s", d);
    snprintf(pac + strlen(pac), sizeof pac - strlen(pac), " %s", p);
}

static void need(const char *cmd, const char *a, const char *d, const char *p)
{
    if (!have(cmd)) note(cmd, a, d, p);
}

static int pkg(const char *names) // pkg-config --exists NAMES
{
    char cmd[512];
    snprintf(cmd, sizeof cmd, "pkg-config --exists %s 2>/dev/null", names);
    return system(cmd) == 0;
}

static int step(const char *cmd)
{
    return system(cmd) == 0;
}

int main(int argc, char **argv)
{
    int placeholders = 0, run = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--placeholders")) placeholders = 1;
        else if (!strcmp(argv[i], "--run")) run = 1;
        else { fprintf(stderr, "usage: %s [--placeholders] [--run]\n", argv[0]); return 1; }
    }
    struct utsname u;
    if (uname(&u) || strcmp(u.sysname, "Linux")) {
        puts("This program is for Linux. On macOS use 'make'; on Windows see docs/build.md.");
        return 1;
    }
    if (strcmp(u.machine, "x86_64") && strcmp(u.machine, "amd64"))
        printf("warning: only x86-64 Linux is tested (this is %s)\n", u.machine);
    if (access("tools/mk/main.c", R_OK)) {
        fputs("Run this from the repository root.\n", stderr);
        return 1;
    }

    // ---- dependency check
    need("make", "make", "make", "make");
    need("git", "git", "git", "git");
    need("curl", "curl", "curl", "curl");
    need("pkg-config", "pkg-config", "pkgconf-pkg-config", "pkgconf");
    if (!have("gcc") && !have("clang") && !have("cc")) note("gcc", "build-essential", "gcc", "gcc");
    need("ffmpeg", "ffmpeg", "ffmpeg", "ffmpeg");
    if (have("pkg-config")) {
        if (!pkg("liblzma zlib")) note("lzma/zlib-dev-headers", "liblzma-dev zlib1g-dev", "xz-devel zlib-devel", "xz zlib");
        if (!pkg("x11 xrandr xi xcursor xinerama"))
            note("X11-dev-headers", "libx11-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev",
                 "libX11-devel libXrandr-devel libXinerama-devel libXcursor-devel libXi-devel",
                 "libx11 libxrandr libxinerama libxcursor libxi");
        if (!pkg("gl")) note("OpenGL-dev-headers", "libgl-dev", "mesa-libGL-devel", "mesa");
        if (!pkg("alsa")) note("ALSA-dev", "libasound2-dev", "alsa-lib-devel", "alsa-lib");
    }
    if (*missing) {
        printf("Missing:%s\n  Debian/Ubuntu: sudo apt install%s\n  Fedora:        sudo dnf install%s\n  Arch:          sudo pacman -S%s\n",
               missing, apt, dnf, pac);
        return 1;
    }
    if (system("ffmpeg -hide_banner -encoders 2>/dev/null | grep -q libvorbis")) {
        puts("ffmpeg was built without libvorbis, which the sound packer needs. Install a full ffmpeg build.");
        return 1;
    }

    // ---- the build tool, then the models: build/assets.c
    mkdir("build", 0777);
    if (!step("make build/mk")) return 1;
    struct stat st;
    if (stat("build/assets.c", &st) && !placeholders && stat("raw/ubc", &st)) {
        const char *url = getenv("WASM_URL");
        if (!url || !*url) url = "https://outonparole-web.vercel.app/outonparole.wasm";
        puts("Fetching the prepared models from the web build ...");
        char cmd[2048];
        snprintf(cmd, sizeof cmd, "curl -fsSL --retry 3 '%s' -o build/outonparole.wasm", url);
        if (step(cmd)) {
            if (!step("build/mk pack --from-web-wasm build/outonparole.wasm")) {
                puts("could not extract the models; falling back to box placeholders");
                remove("build/assets.c");
            }
        } else {
            puts("Offline or blocked: building with box placeholder models (see docs/build.md, 'Model inputs').");
        }
    }

    // ---- build
    if (!step("make linux-native")) return 1;
    puts("");
    step("ls -l dist/OutOnParole-linux");
    puts("Run: ./dist/OutOnParole-linux   (needs a graphical X11/XWayland session and OpenGL 3.3)");
    if (run) execl("./dist/OutOnParole-linux", "./dist/OutOnParole-linux", (char *)NULL);
    return 0;
}
