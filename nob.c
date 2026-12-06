// Out on Parole build script (https://github.com/tsoding/nob.h). The default build needs only a C compiler, and git
// the first time (to fetch raylib and miniaudio into raw/). Everything else below is optional.
//
//   cc -o nob nob.c      once; after that ./nob rebuilds itself when this file changes
//   ./nob [command] [options]       ./nob help  prints this with what each option needs
//
// commands   run (default: build and start)   build   release   windows (cross-compile with MinGW)
//            viewer   relay   test [GAME]   clean   help
// options    --models=placeholder|web|blender   where the car/person/gun models come from   (default: placeholder)
//            --pack=none|lzma|auto              compress the model pack with liblzma           (default: none)
//            --audio=raw|ffmpeg|auto            re-encode the sounds with ffmpeg+libvorbis     (default: raw)
//            --best                             --pack=auto --audio=auto: use whatever is installed
//            --release                          optimised, stripped build (what `release` does, but usable with `windows`)
//            -- ARGS                            (with run) pass ARGS on to the game
// The settings are remembered in build/, so `./nob --models=web --pack=lzma` once is enough; later runs reuse them.
// Environment: CC (compiler), HOSTCC (for the generator when cross-compiling), BLENDER, FFMPEG (executables), WASM_URL (where --models=web downloads from).
#define NOB_IMPLEMENTATION
#include "nob.h"

#include <stdlib.h>
#include <string.h>

// ---- what we build for
enum { OS_LINUX, OS_MAC, OS_WINDOWS };
#if defined(_WIN32)
#  define HOST_OS OS_WINDOWS
#  define NULL_DEV "NUL"
#elif defined(__APPLE__)
#  define HOST_OS OS_MAC
#  define NULL_DEV "/dev/null"
#else
#  define HOST_OS OS_LINUX
#  define NULL_DEV "/dev/null"
#endif

static int target = HOST_OS;
static bool release_build = false;
static const char *cc = NULL;        // compiles the game (MinGW when cross-compiling)
static const char *host_cc = NULL;   // compiles what runs on this machine: the generator, probes, test tools (HOSTCC)

// pinned, so a fresh clone builds the same way every time
#define RAYLIB_URL "https://github.com/raysan5/raylib.git"
#define RAYLIB_COMMIT "02566453880e06bec97f5b8160fa6fe1e98397ca"
#define MINIAUDIO_URL "https://github.com/mackron/miniaudio.git"
#define MINIAUDIO_TAG "0.11.24"

#define BUILD "build"
#define RL_SRC "raw/raylib/src"
#define EXE_NAME (target == OS_WINDOWS ? "OutOnParole.exe" : "outonparole")

static const char *rl_modules[] = { "rcore", "rmodels", "rshapes", "rtextures", "rtext", "rglfw" };

// ---- small helpers

static bool run_quiet(const char *a, const char *b)   // does `a b` run and succeed? (for tool detection)
{
    Nob_Cmd cmd = { 0 };
    nob_cmd_append(&cmd, a, b);
    Nob_Log_Handler *saved = nob_get_log_handler();
    nob_set_log_handler(nob_null_log_handler);   // a missing tool is an answer here, not an error
    bool ok = nob_cmd_run(&cmd, .stdout_path = NULL_DEV, .stderr_path = NULL_DEV);
    nob_set_log_handler(saved);
    return ok;
}

static bool ends_with(const char *s, const char *suffix)
{
    size_t n = strlen(s), m = strlen(suffix);
    return n >= m && !strcmp(s + n - m, suffix);
}

// every file in dir whose name ends in ext, as dir/name
static bool list_files(const char *dir, const char *ext, Nob_File_Paths *out)
{
    Nob_File_Paths names = { 0 };
    if (!nob_read_entire_dir(dir, &names)) return false;
    for (size_t i = 0; i < names.count; i++)
        if (ends_with(names.items[i], ext)) nob_da_append(out, nob_temp_sprintf("%s/%s", dir, names.items[i]));
    return true;
}

static void append_all(Nob_Cmd *cmd, const char **items, size_t n)
{
    for (size_t i = 0; i < n; i++) nob_cmd_append(cmd, items[i]);
}

static bool stale(const char *out, Nob_File_Paths *in)
{
    return nob_needs_rebuild(out, in->items, in->count) != 0;
}

static void need_hint_x11(void)
{
    if (target != OS_LINUX) return;
    nob_log(NOB_INFO, "Linux needs the X11 development headers for raylib's window code, e.g.");
    nob_log(NOB_INFO, "  Debian/Ubuntu: sudo apt install build-essential git libx11-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev libgl-dev");
    nob_log(NOB_INFO, "  Fedora:        sudo dnf install gcc git libX11-devel libXrandr-devel libXinerama-devel libXcursor-devel libXi-devel mesa-libGL-devel");
    nob_log(NOB_INFO, "  Arch:          sudo pacman -S base-devel git libx11 libxrandr libxinerama libxcursor libxi mesa");
}

// ---- 1. the two libraries: cloned into raw/ when they are not there yet

static bool fetch_dependencies(void)
{
    if (!nob_mkdir_if_not_exists("raw")) return false;
    bool need_rl = !nob_file_exists(RL_SRC "/raylib.h"), need_ma = !nob_file_exists("raw/miniaudio/miniaudio.h");
    if (!need_rl && !need_ma) return true;
    if (!run_quiet("git", "--version")) {
        nob_log(NOB_ERROR, "git is needed once, to fetch the libraries. Or put them there yourself:");
        if (need_rl) nob_log(NOB_ERROR, "  raylib (commit " RAYLIB_COMMIT ")  ->  raw/raylib");
        if (need_ma) nob_log(NOB_ERROR, "  miniaudio " MINIAUDIO_TAG " (miniaudio.h)  ->  raw/miniaudio/miniaudio.h");
        return false;
    }
    Nob_Cmd cmd = { 0 };
    if (need_rl) {
        nob_log(NOB_INFO, "fetching raylib into raw/raylib");
        nob_cmd_append(&cmd, "git", "init", "-q", "raw/raylib");
        if (!nob_cmd_run(&cmd)) return false;
        nob_cmd_append(&cmd, "git", "-C", "raw/raylib", "remote", "add", "origin", RAYLIB_URL);
        if (!nob_cmd_run(&cmd)) return false;
        nob_cmd_append(&cmd, "git", "-C", "raw/raylib", "fetch", "-q", "--depth", "1", "origin", RAYLIB_COMMIT);
        if (!nob_cmd_run(&cmd)) return false;
        nob_cmd_append(&cmd, "git", "-C", "raw/raylib", "-c", "advice.detachedHead=false", "checkout", "-q", "FETCH_HEAD");
        if (!nob_cmd_run(&cmd)) return false;
    }
    if (need_ma) {
        nob_log(NOB_INFO, "fetching miniaudio into raw/miniaudio");
        nob_cmd_append(&cmd, "git", "-c", "advice.detachedHead=false", "clone", "-q", "--depth", "1", "--branch", MINIAUDIO_TAG,
                       MINIAUDIO_URL, "raw/miniaudio");
        if (!nob_cmd_run(&cmd)) return false;
    }
    return true;
}

// ---- options and what is installed

static const char *opt_models = NULL, *opt_pack = NULL, *opt_audio = NULL;   // as given on the command line, NULL = keep
static const char *gen_bin = BUILD "/gen";

static void set_env(const char *k, const char *v)
{
#ifdef _WIN32
    _putenv_s(k, v);
#else
    setenv(k, v, 1);
#endif
}

static bool have_lzma(void)   // liblzma headers and library
{
    if (!nob_mkdir_if_not_exists(BUILD)) return false;
    static const char probe[] = "#include <lzma.h>\nint main(void) { return (int)lzma_version_number() == 0; }\n";
    if (!nob_write_entire_file(BUILD "/.lzma.c", probe, sizeof probe - 1)) return false;
    Nob_Cmd cmd = { 0 };
    nob_cmd_append(&cmd, host_cc, BUILD "/.lzma.c", "-o", BUILD "/.lzma", "-llzma");
    Nob_Log_Handler *saved = nob_get_log_handler();
    nob_set_log_handler(nob_null_log_handler);
    bool ok = nob_cmd_run(&cmd, .stdout_path = NULL_DEV, .stderr_path = NULL_DEV);
    nob_set_log_handler(saved);
    return ok;
}

static const char *ffmpeg_exe(void)
{
    const char *e = getenv("FFMPEG");
    if (e && *e) return e;
    return nob_file_exists("/opt/homebrew/opt/ffmpeg-full/bin/ffmpeg") ? "/opt/homebrew/opt/ffmpeg-full/bin/ffmpeg" : "ffmpeg";
}

static bool have_ffmpeg_vorbis(void)   // homebrew's plain ffmpeg has no libvorbis; ffmpeg-full does
{
    if (!nob_mkdir_if_not_exists(BUILD)) return false;
    Nob_Cmd cmd = { 0 };
    nob_cmd_append(&cmd, ffmpeg_exe(), "-hide_banner", "-encoders");
    Nob_Log_Handler *saved = nob_get_log_handler();
    nob_set_log_handler(nob_null_log_handler);
    bool ran = nob_cmd_run(&cmd, .stdout_path = BUILD "/.encoders.txt", .stderr_path = NULL_DEV);
    nob_set_log_handler(saved);
    if (!ran) return false;
    Nob_String_Builder sb = { 0 };
    bool ok = nob_read_entire_file(BUILD "/.encoders.txt", &sb);
    if (ok) { nob_sb_append_null(&sb); ok = strstr(sb.items, "libvorbis") != NULL; }
    nob_sb_free(sb);
    return ok;
}

// a remembered setting: build/<name>.stamp holds one line
static const char *stamp_read(const char *name)
{
    Nob_String_Builder sb = { 0 };
    const char *path = nob_temp_sprintf(BUILD "/%s.stamp", name);
    if (!nob_file_exists(path) || !nob_read_entire_file(path, &sb)) return NULL;
    nob_sb_append_null(&sb);
    char *nl = strchr(sb.items, '\n');
    if (nl) *nl = 0;
    return nob_temp_strdup(sb.items);
}

static void stamp_write(const char *name, const char *value)
{
    const char *line = nob_temp_sprintf("%s\n", value);
    nob_write_entire_file(nob_temp_sprintf(BUILD "/%s.stamp", name), line, strlen(line));
}

// the first word of a stamp ("web lzma" -> "web"), or `fallback`
static const char *word(const char *stamp, int n, const char *fallback)
{
    if (!stamp) return fallback;
    const char *p = stamp;
    for (;; n--) {
        while (*p == ' ') p++;
        if (!*p) return fallback;
        const char *e = p;
        while (*e && *e != ' ') e++;
        if (n == 0) return nob_temp_strndup(p, (size_t)(e - p));
        p = e;
    }
}

static bool one_of(const char *v, const char *a, const char *b, const char *c)
{
    return !strcmp(v, a) || !strcmp(v, b) || (c && !strcmp(v, c));
}

// ---- 2. generated sources: build/assets.c (models), build/sfx.c (sounds), build/game_icon.c (window icon)

static bool build_generator(bool lzma)
{
    gen_bin = lzma ? BUILD "/gen-lzma" : BUILD "/gen";
    Nob_File_Paths in = { 0 };
    if (!list_files("tools/gen", ".c", &in) || !list_files("tools/gen", ".h", &in)) return false;
    if (!stale(gen_bin, &in)) return true;
    nob_log(NOB_INFO, "building the asset generator%s", lzma ? " (with liblzma)" : "");
    Nob_Cmd cmd = { 0 };
    nob_cmd_append(&cmd, host_cc, "-std=gnu11", "-O1", "-w");
    if (lzma) nob_cmd_append(&cmd, "-DHAVE_LZMA");
    for (size_t i = 0; i < in.count; i++)
        if (ends_with(in.items[i], ".c")) nob_cmd_append(&cmd, in.items[i]);
    nob_cmd_append(&cmd, "-o", gen_bin, "-lm");
    if (lzma) nob_cmd_append(&cmd, "-llzma");
    return nob_cmd_run(&cmd);
}

static bool run_gen(const char *a, const char *b, const char *c)
{
    Nob_Cmd cmd = { 0 };
    nob_cmd_append(&cmd, gen_bin, a);
    if (b) nob_cmd_append(&cmd, b);
    if (c) nob_cmd_append(&cmd, c);
    return nob_cmd_run(&cmd);
}

static bool models_from_blender(bool lzma);   // below

// --models=web: the verified browser build embeds the same model pack (needs curl; WASM_URL overrides the address)
static bool models_from_web(void)
{
    if (!nob_file_exists(BUILD "/outonparole.wasm")) {
        if (!run_quiet("curl", "--version")) {
            nob_log(NOB_ERROR, "--models=web needs curl. Or download the .wasm yourself to build/outonparole.wasm.");
            return false;
        }
        const char *url = getenv("WASM_URL");
        if (!url || !*url) url = "https://outonparole-web.vercel.app/outonparole.wasm";
        nob_log(NOB_INFO, "downloading the browser build's model pack");
        Nob_Cmd cmd = { 0 };
        nob_cmd_append(&cmd, "curl", "-fsSL", "--retry", "3", url, "-o", BUILD "/outonparole.wasm");
        if (!nob_cmd_run(&cmd)) {
            nob_log(NOB_ERROR, "the download failed. Check the network and WASM_URL, or save the file as build/outonparole.wasm and run again.");
            return false;
        }
    }
    if (run_gen("import-wasm", BUILD "/outonparole.wasm", NULL)) return true;
    nob_delete_file(BUILD "/outonparole.wasm");   // not the verified build: do not keep it, the next run downloads again
    return false;
}

static bool generate_assets(void)
{
    // --- settings: what was asked for now, else what was used last time, else the defaults
    const char *old_models = stamp_read("models");
    const char *models = opt_models ? opt_models : word(old_models, 0, nob_file_exists(BUILD "/assets.c") ? "existing" : "placeholder");
    const char *pack = opt_pack ? opt_pack : word(old_models, 1, "none");
    const char *audio = opt_audio ? opt_audio : (stamp_read("audio") ? stamp_read("audio") : "raw");
    if (!one_of(models, "placeholder", "web", "blender") && strcmp(models, "existing")) { nob_log(NOB_ERROR, "--models= takes placeholder, web or blender"); return false; }
    if (!one_of(pack, "none", "lzma", "auto")) { nob_log(NOB_ERROR, "--pack= takes none, lzma or auto"); return false; }
    if (!one_of(audio, "raw", "ffmpeg", "auto")) { nob_log(NOB_ERROR, "--audio= takes raw, ffmpeg or auto"); return false; }

    if (!strcmp(pack, "auto")) {
        pack = have_lzma() ? "lzma" : "none";
        nob_log(NOB_INFO, "--pack=auto: %s", !strcmp(pack, "lzma") ? "liblzma found, compressing the models" : "no liblzma, storing the models uncompressed");
    }
    if (!strcmp(audio, "auto")) {
        audio = have_ffmpeg_vorbis() ? "ffmpeg" : "raw";
        nob_log(NOB_INFO, "--audio=auto: %s", !strcmp(audio, "ffmpeg") ? "ffmpeg with libvorbis found, re-encoding the sounds" : "no ffmpeg with libvorbis, embedding the .ogg files as they are");
    }
    bool lzma = !strcmp(pack, "lzma");
    if (lzma && !strcmp(models, "web")) lzma = false;   // the browser pack arrives already compressed
    if (lzma && !have_lzma()) {
        nob_log(NOB_ERROR, "--pack=lzma needs the liblzma headers: apt install liblzma-dev | dnf install xz-devel | brew install xz | pacman -S xz (MSYS2: mingw-w64-x86_64-xz)");
        return false;
    }
    if (!strcmp(audio, "ffmpeg") && !have_ffmpeg_vorbis()) {
        nob_log(NOB_ERROR, "--audio=ffmpeg needs ffmpeg built with libvorbis (set FFMPEG=/path/to/ffmpeg if it is not on PATH; on macOS: brew install ffmpeg-full).");
        return false;
    }
    if (!build_generator(lzma)) return false;

    // --- models: regenerated only when the setting changed (or nothing is there yet), never behind your back
    const char *want = !strcmp(models, "web") ? "web" : nob_temp_sprintf("%s %s", models, lzma ? "lzma" : "none");
    if (strcmp(models, "existing") && (!nob_file_exists(BUILD "/assets.c") || !old_models || strcmp(want, old_models))) {
        bool ok = false;
        nob_log(NOB_INFO, "models: %s%s", models, lzma ? " (lzma-compressed)" : "");
        if (!strcmp(models, "web")) ok = models_from_web();
        else if (!strcmp(models, "blender")) ok = models_from_blender(lzma);
        else ok = lzma ? run_gen("placeholders", "--lzma", NULL) : run_gen("placeholders", NULL, NULL);
        if (!ok) return false;
        stamp_write("models", want);
    }

    // --- sounds
    const char *old_audio = stamp_read("audio");
    Nob_File_Paths sfx_in = { 0 };
    if (!list_files("assets/sfx", ".ogg", &sfx_in)) return false;
    nob_da_append(&sfx_in, "src/game.h");
    nob_da_append(&sfx_in, gen_bin);
    if (stale(BUILD "/sfx.c", &sfx_in) || !old_audio || strcmp(old_audio, audio)) {
        nob_log(NOB_INFO, "sounds: %s", !strcmp(audio, "ffmpeg") ? "re-encoded with ffmpeg (this takes a moment)" : "embedded as they are");
        if (!(!strcmp(audio, "ffmpeg") ? run_gen("pack-sfx", "--ffmpeg", NULL) : run_gen("pack-sfx", NULL, NULL))) return false;
        stamp_write("audio", audio);
    }
    Nob_File_Paths icon_in = { 0 };
    nob_da_append(&icon_in, "assets/icon.svg");
    nob_da_append(&icon_in, gen_bin);
    if (stale(BUILD "/game_icon.c", &icon_in) && !run_gen("icon", "assets/icon.svg", BUILD "/game_icon.c")) return false;
    return true;
}

// ---- 3. compiling

static void flags_common(Nob_Cmd *cmd)
{
    nob_cmd_append(cmd, cc, "-std=gnu11");
    if (release_build) nob_cmd_append(cmd, "-O2", "-DRELEASE", "-w");
    else nob_cmd_append(cmd, "-O2", "-g", "-w");
    // Linux release: one section per function and variable, so the linker can drop what nothing uses (--gc-sections
    // below), about 18% off the executable. Measured the other way round on MinGW (the .exe grew 4x), so only here.
    if (release_build && target == OS_LINUX) nob_cmd_append(cmd, "-ffunction-sections", "-fdata-sections");
    nob_cmd_append(cmd, "-I" RL_SRC, "-Iraw/miniaudio", "-Isrc");
}

// compiles each source to objdir/<name>.o when it is out of date, in parallel; the objects go on `objs`
static bool compile_all(const char **srcs, size_t n, const char *objdir, const char **extra, size_t nextra,
                        Nob_File_Paths *deps, Nob_File_Paths *objs, bool raylib)
{
    Nob_Procs procs = { 0 };
    bool ok = true;
    if (!nob_mkdir_if_not_exists(objdir)) return false;
    for (size_t i = 0; i < n; i++) {
        const char *slash = strrchr(srcs[i], '/');
        char base[256];
        snprintf(base, sizeof base, "%s", slash ? slash + 1 : srcs[i]);
        char *dot = strrchr(base, '.');
        if (dot) *dot = 0;
        const char *obj = nob_temp_sprintf("%s/%s.o", objdir, base);
        nob_da_append(objs, obj);
        Nob_File_Paths in = { 0 };
        nob_da_append(&in, srcs[i]);
        if (deps) for (size_t k = 0; k < deps->count; k++) nob_da_append(&in, deps->items[k]);
        if (!stale(obj, &in)) { nob_da_free(in); continue; }
        nob_da_free(in);
        Nob_Cmd cmd = { 0 };
        flags_common(&cmd);
        append_all(&cmd, extra, nextra);
        if (raylib && target == OS_MAC && !strcmp(base, "rglfw")) nob_cmd_append(&cmd, "-x", "objective-c");
        nob_cmd_append(&cmd, "-c", srcs[i], "-o", obj);
        if (!nob_cmd_run(&cmd, .async = &procs)) ok = false;
    }
    if (!nob_procs_flush(&procs)) ok = false;
    return ok;
}

static bool build_raylib(Nob_File_Paths *objs)
{
    // the same feature set the game has always been built with; raylib's audio module is not built (miniaudio does that)
    static const char *defs[] = {
        "-w", "-DPLATFORM_DESKTOP_GLFW", "-DGRAPHICS_API_OPENGL_33", "-D_DEFAULT_SOURCE", "-DNDEBUG", "-fno-strict-aliasing",
        "-I" RL_SRC "/external/glfw/include",
        "-DSUPPORT_FILEFORMAT_OBJ=0", "-DSUPPORT_FILEFORMAT_MTL=0", "-DSUPPORT_FILEFORMAT_IQM=0", "-DSUPPORT_FILEFORMAT_GLTF=0",
        "-DSUPPORT_FILEFORMAT_VOX=0", "-DSUPPORT_FILEFORMAT_M3D=0", "-DSUPPORT_MESH_GENERATION=0",
        "-DSUPPORT_CAMERA_SYSTEM=0", "-DSUPPORT_GESTURES_SYSTEM=0", "-DSUPPORT_RPRAND_GENERATOR=0",
        "-DSUPPORT_SCREEN_CAPTURE=0", "-DSUPPORT_AUTOMATION_EVENTS=0", "-DSUPPORT_CLIPBOARD_IMAGE=0",
        "-DSUPPORT_MOUSE_GESTURES=0", "-DSUPPORT_SSH_KEYBOARD_RPI=0",
        "-DSUPPORT_FILEFORMAT_BMP=0", "-DSUPPORT_FILEFORMAT_GIF=0", "-DSUPPORT_FILEFORMAT_QOI=0", "-DSUPPORT_FILEFORMAT_DDS=0",
        "-DSUPPORT_FILEFORMAT_TTF=0", "-DSUPPORT_FILEFORMAT_FNT=0", "-DSUPPORT_FILEFORMAT_WAV=0", "-DSUPPORT_FILEFORMAT_MP3=0",
        "-DSUPPORT_FILEFORMAT_QOA=0", "-DSUPPORT_FILEFORMAT_XM=0", "-DSUPPORT_FILEFORMAT_MOD=0", "-DSUPPORT_FILEFORMAT_FLAC=0",
        NULL,
    };
    Nob_Cmd extra = { 0 };
    for (int i = 0; defs[i]; i++) nob_cmd_append(&extra, defs[i]);
    if (target == OS_LINUX) nob_cmd_append(&extra, "-D_GLFW_X11");
    if (target == OS_WINDOWS) nob_cmd_append(&extra, "-DUNICODE");
    const char *srcs[sizeof rl_modules / sizeof *rl_modules];
    for (size_t i = 0; i < sizeof rl_modules / sizeof *rl_modules; i++)
        srcs[i] = nob_temp_sprintf(RL_SRC "/%s.c", rl_modules[i]);
    const char *dir = nob_temp_sprintf(BUILD "/raylib-%s%s", target == OS_WINDOWS ? "win" : target == OS_MAC ? "mac" : "linux",
                                       release_build ? "-rel" : "");
    nob_log(NOB_INFO, "raylib: compiling what is out of date (the first build takes a little while)");
    bool ok = compile_all(srcs, sizeof srcs / sizeof *srcs, dir, extra.items, extra.count, NULL, objs, true);
    if (!ok) need_hint_x11();
    return ok;
}

static void link_flags(Nob_Cmd *cmd)
{
    if (target == OS_LINUX) nob_cmd_append(cmd, "-lm", "-lpthread", "-ldl", "-lrt");
    if (target == OS_MAC)
        nob_cmd_append(cmd, "-framework", "OpenGL", "-framework", "Cocoa", "-framework", "IOKit", "-framework", "CoreVideo",
                       "-framework", "CoreAudio", "-framework", "AudioToolbox", "-framework", "QuartzCore");
    if (target == OS_WINDOWS) {
        nob_cmd_append(cmd, "-static", "-lopengl32", "-lgdi32", "-lwinmm", "-lshell32", "-lws2_32", "-lole32");
        if (release_build) nob_cmd_append(cmd, "-mwindows");
    }
    if (release_build && target == OS_LINUX) nob_cmd_append(cmd, "-Wl,--gc-sections");
    if (release_build && target != OS_MAC) nob_cmd_append(cmd, "-s");
}

static bool build_game(void)
{
    if (!nob_mkdir_if_not_exists(BUILD)) return false;
    if (!fetch_dependencies() || !generate_assets()) return false;

    Nob_File_Paths objs = { 0 };
    if (!build_raylib(&objs)) return false;

    // the game: src/*.c plus the three generated files; every object depends on every header
    Nob_File_Paths src = { 0 }, headers = { 0 };
    if (!list_files("src", ".c", &src) || !list_files("src", ".h", &headers)) return false;
    nob_da_append(&src, BUILD "/assets.c");
    nob_da_append(&src, BUILD "/sfx.c");
    nob_da_append(&src, BUILD "/game_icon.c");
    const char *dir = nob_temp_sprintf(BUILD "/game-%s%s", target == OS_WINDOWS ? "win" : target == OS_MAC ? "mac" : "linux",
                                       release_build ? "-rel" : "");
    nob_log(NOB_INFO, "compiling the game");
    size_t first_game_obj = objs.count;
    if (!compile_all(src.items, src.count, dir, NULL, 0, &headers, &objs, false)) return false;

    const char *exe = EXE_NAME;
    if (!stale(exe, &objs)) { nob_log(NOB_INFO, "%s is up to date", exe); return true; }
    (void)first_game_obj;
    Nob_Cmd cmd = { 0 };
    nob_cmd_append(&cmd, cc);
    nob_cmd_append(&cmd, "-o", exe);
    for (size_t i = 0; i < objs.count; i++) nob_cmd_append(&cmd, objs.items[i]);
    link_flags(&cmd);
    if (!nob_cmd_run(&cmd)) return false;
    nob_log(NOB_INFO, "built %s", exe);
    return true;
}

// ---- 4. --models=blender: the real models from the source packs (needs Blender and the packs in raw/, see DOCS.md)

static const char *find_blender(void)
{
    const char *b = getenv("BLENDER");
    if (b && *b) return b;
    if (run_quiet("blender", "--version")) return "blender";
    if (nob_file_exists("/Applications/Blender.app/Contents/MacOS/Blender")) return "/Applications/Blender.app/Contents/MacOS/Blender";
    return NULL;
}

static bool blender_run(const char *blender, const char *script, const char *npz)
{
    if (npz && nob_file_exists(npz) && !nob_needs_rebuild1(npz, script)) { nob_log(NOB_INFO, "%s is up to date", npz); return true; }
    Nob_Cmd cmd = { 0 };
    nob_cmd_append(&cmd, blender, "-b", "--python-exit-code", "1", "--python", script);
    return nob_cmd_run(&cmd);
}

static bool models_from_blender(bool lzma)
{
    const char *blender = find_blender();
    if (!blender) {
        nob_log(NOB_ERROR, "--models=blender needs Blender (put it on PATH or set BLENDER=/path/to/blender) and the source packs in raw/.");
        nob_log(NOB_ERROR, "Without it: --models=web (needs curl) or the default placeholder boxes.");
        return false;
    }
    const char *cars = getenv("CAR_MODELS");
    const char *needed[] = { "raw/ubc", "raw/ual", "raw/guns", "raw/heli/heli.glb" };
    bool missing = false;
    for (size_t i = 0; i < sizeof needed / sizeof *needed; i++)
        if (!nob_file_exists(needed[i])) { nob_log(NOB_ERROR, "missing %s (see \"Real models\" in DOCS.md)", needed[i]); missing = true; }
    if (!cars && !nob_file_exists("raw/cars")) { nob_log(NOB_ERROR, "missing raw/cars (or set CAR_MODELS)"); missing = true; }
    if (missing) return false;
    // each prep script runs inside Blender (its bundled Python and numpy do the work) and leaves a .npz;
    // tools/blender/pack.py then writes build/assets.c. up-to-date .npz files are reused (./nob clean to redo them)
    set_env("OOP_LZMA", lzma ? "1" : "0");
    return blender_run(blender, "tools/blender/prep_cars.py", BUILD "/cars.npz") &&
           blender_run(blender, "tools/blender/prep_chars.py", BUILD "/chars.npz") &&
           blender_run(blender, "tools/blender/prep_guns.py", BUILD "/guns.npz") &&
           blender_run(blender, "tools/blender/pack.py", NULL);
}

// ---- 5. tools: viewer, relay, network checks

static bool build_tool(const char *out, const char **srcs, size_t n, bool werror)
{
    Nob_Cmd cmd = { 0 };
    nob_cmd_append(&cmd, host_cc, "-std=gnu11", "-O2", "-Wall", "-Wextra", "-Itools", "-Isrc");
    if (werror) nob_cmd_append(&cmd, "-Werror");
    append_all(&cmd, srcs, n);
    nob_cmd_append(&cmd, "-o", out);
    if (target == OS_WINDOWS) nob_cmd_append(&cmd, "-lws2_32", "-lbcrypt");
    else nob_cmd_append(&cmd, "-lm", "-lpthread");
    return nob_cmd_run(&cmd);
}

static bool build_relay(void)
{
    if (!nob_mkdir_if_not_exists(BUILD) || !nob_mkdir_if_not_exists(BUILD "/tools")) return false;
    const char *s[] = { "tools/relay.c" };
    return build_tool(BUILD "/tools/relay", s, 1, false);
}

static bool run_checks(const char *game)
{
    if (!nob_mkdir_if_not_exists(BUILD) || !nob_mkdir_if_not_exists(BUILD "/tools")) return false;
    const char *probe[] = { "tools/net_session.c", "tools/net_probe.c" };
    const char *lobby[] = { "src/netplay.c", "tools/net_lobby_probe.c" };
    const char *t1[] = { "tools/net_test.c" }, *t2[] = { "tools/test_lobby.c" };
    if (!build_tool(BUILD "/tools/net_probe", probe, 2, false) || !build_tool(BUILD "/tools/net_lobby", lobby, 2, false) ||
        !build_tool(BUILD "/tools/net_test", t1, 1, false) || !build_tool(BUILD "/tools/test_lobby", t2, 1, false))
        return false;
    Nob_Cmd cmd = { 0 };
    nob_cmd_append(&cmd, BUILD "/tools/net_test", BUILD "/tools/net_probe");
    if (!nob_cmd_run(&cmd)) return false;
    nob_cmd_append(&cmd, BUILD "/tools/test_lobby", BUILD "/tools/net_lobby");
    if (!nob_cmd_run(&cmd)) return false;
    if (game) {   // two muted games in one lobby; run under xvfb-run on a headless box
        const char *mp[] = { "tools/test_multiplayer.c" };
        if (!build_relay() || !build_tool(BUILD "/tools/test_multiplayer", mp, 1, false)) return false;
        nob_cmd_append(&cmd, BUILD "/tools/test_multiplayer", game);
        if (!nob_cmd_run(&cmd)) return false;
        nob_cmd_append(&cmd, BUILD "/tools/test_multiplayer", game, "--relay");
        if (!nob_cmd_run(&cmd)) return false;
    }
    return true;
}

static bool build_viewer(void)
{
    if (!nob_mkdir_if_not_exists(BUILD) || !fetch_dependencies() || !generate_assets()) return false;
    Nob_File_Paths objs = { 0 };
    if (!build_raylib(&objs)) return false;
    Nob_Cmd cmd = { 0 };
    flags_common(&cmd);
    nob_cmd_append(&cmd, "tools/viewer.c", "src/pack.c", BUILD "/assets.c");
    for (size_t i = 0; i < objs.count; i++) nob_cmd_append(&cmd, objs.items[i]);
    nob_cmd_append(&cmd, "-o", BUILD "/viewer");
    link_flags(&cmd);
    if (!nob_cmd_run(&cmd)) return false;
    Nob_Cmd run = { 0 };
    nob_cmd_append(&run, BUILD "/viewer");
    return nob_cmd_run(&run);
}

// ---- main

static void print_help(void)
{
    puts("Out on Parole build script\n"
         "\n"
         "  cc -o nob nob.c && ./nob [command] [options]\n"
         "\n"
         "commands:  run (default)  build  release  windows  viewer  relay  test [GAME]  clean  help\n"
         "\n"
         "options (remembered in build/, so you only give them once):\n"
         "  --models=placeholder   box models for cars, people, guns, helicopter (default)    needs: nothing\n"
         "  --models=web           the real models from the browser build's .wasm             needs: curl\n"
         "  --models=blender       the real models, built from the source packs in raw/       needs: Blender + the packs\n"
         "  --pack=none            model pack stored as it is (default)                       needs: nothing\n"
         "  --pack=lzma            model pack LZMA-compressed (smaller exe)                   needs: liblzma headers\n"
         "  --audio=raw            sounds embedded as they are (default)                      needs: nothing\n"
         "  --audio=ffmpeg         sounds re-encoded into two vorbis streams (smaller exe)    needs: ffmpeg with libvorbis\n"
         "  --pack=auto / --audio=auto   use the compression only if it is installed\n"
         "  --best                 --pack=auto --audio=auto\n"
         "  --release              optimised, stripped build; the same as the release command, and works with windows too\n"
         "  -- ARGS                with run: pass ARGS to the game\n"
         "\n"
         "always needed: a C compiler; git the first time (fetches raylib and miniaudio into raw/);\n"
         "on Linux the X11/OpenGL headers raylib uses. Environment: CC, HOSTCC, BLENDER, FFMPEG, WASM_URL.");
}

static bool run_game(int argc, char **argv)
{
    Nob_Cmd cmd = { 0 };
    nob_cmd_append(&cmd, nob_temp_sprintf("./%s", EXE_NAME));
    for (int i = 0; i < argc; i++) nob_cmd_append(&cmd, argv[i]);
    return nob_cmd_run(&cmd);
}

int main(int argc, char **argv)
{
    NOB_GO_REBUILD_URSELF(argc, argv);
    nob_shift(argv, argc);   // the program name

    const char *command = NULL;
    char **game_args = NULL;
    int ngame = 0;
    while (argc > 0) {
        const char *a = nob_shift(argv, argc);
        if (!strcmp(a, "--")) { game_args = argv; ngame = argc; break; }
        if (!strncmp(a, "--models=", 9)) opt_models = a + 9;
        else if (!strncmp(a, "--pack=", 7)) opt_pack = a + 7;
        else if (!strncmp(a, "--audio=", 8)) opt_audio = a + 8;
        else if (!strcmp(a, "--best")) { if (!opt_pack) opt_pack = "auto"; if (!opt_audio) opt_audio = "auto"; }
        else if (!strcmp(a, "--release")) release_build = true;
        else if (!strcmp(a, "--help") || !strcmp(a, "-h")) command = "help";
        else if (a[0] == '-') { nob_log(NOB_ERROR, "unknown option '%s' (./nob help lists them)", a); return 1; }
        else if (!command) command = a;
        else if (!strcmp(command, "test")) { game_args = argv - 1; ngame = argc + 1; break; }   // test GAME
        else { nob_log(NOB_ERROR, "unexpected argument '%s'", a); return 1; }
    }
    if (!command) command = "run";

    cc = getenv("CC");
    if (!cc || !*cc) cc = HOST_OS == OS_WINDOWS ? "gcc" : "cc";
    host_cc = getenv("HOSTCC");
    if (!host_cc || !*host_cc) host_cc = cc;   // the same compiler, until `windows` swaps cc for MinGW

    if (!strcmp(command, "help")) { print_help(); return 0; }
    if (!strcmp(command, "windows")) {
        target = OS_WINDOWS;
        if (HOST_OS != OS_WINDOWS && !getenv("CC")) cc = "x86_64-w64-mingw32-gcc";
        command = "build";
    }
    if (!strcmp(command, "release")) { release_build = true; command = "build"; }

    if (!strcmp(command, "build")) return build_game() ? 0 : 1;
    if (!strcmp(command, "run")) return build_game() && run_game(ngame, game_args) ? 0 : 1;
    if (!strcmp(command, "viewer")) return build_viewer() ? 0 : 1;
    if (!strcmp(command, "relay")) return build_relay() ? 0 : 1;
    if (!strcmp(command, "test")) return run_checks(ngame > 0 ? game_args[0] : NULL) ? 0 : 1;
    if (!strcmp(command, "clean")) {
        nob_log(NOB_INFO, "removing build/ and the game binary (raw/ is kept)");
        Nob_Cmd cmd = { 0 };
        if (HOST_OS == OS_WINDOWS) nob_cmd_append(&cmd, "cmd", "/c", "rmdir", "/s", "/q", "build");
        else nob_cmd_append(&cmd, "rm", "-rf", BUILD, "outonparole", "OutOnParole.exe");
        nob_cmd_run(&cmd);
        return 0;
    }
    nob_log(NOB_ERROR, "unknown command '%s'. ./nob help lists them.", command);
    return 1;
}
