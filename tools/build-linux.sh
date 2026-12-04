#!/bin/sh
# Native Linux (x86-64) build, no Docker:  tools/build-linux.sh [--placeholders] [--run]
#   --placeholders  skip the model download and use simple box models
#   --run           start the game after building
# Output: dist/OutOnParole-linux. Env: PYTHON, LINUX_TOOLCHAIN=gcc|clang, WASM_URL
set -e
cd "$(dirname "$0")/.."
PYTHON=${PYTHON:-python3}
WASM_URL=${WASM_URL:-https://outonparole-web.vercel.app/outonparole.wasm}
PLACEHOLDERS=0; RUN=0
for a in "$@"; do
    case $a in --placeholders) PLACEHOLDERS=1 ;; --run) RUN=1 ;;
    *) echo "usage: $0 [--placeholders] [--run]"; exit 1 ;; esac
done

[ "$(uname -s)" = Linux ] || { echo "This script is for Linux. On macOS use 'make'; on Windows see docs/build.md."; exit 1; }
case $(uname -m) in x86_64|amd64) ;; *) echo "warning: only x86-64 Linux is tested (this is $(uname -m))" ;; esac

# ---- dependency check
missing=""; pkgs_apt=""; pkgs_dnf=""; pkgs_pac=""
need() { # need <command> <apt> <dnf> <pacman>
    command -v "$1" >/dev/null 2>&1 && return
    missing="$missing $1"; pkgs_apt="$pkgs_apt $2"; pkgs_dnf="$pkgs_dnf $3"; pkgs_pac="$pkgs_pac $4"
}
need make make make make
need git git git git
need "$PYTHON" python3 python3 python
need pkg-config pkg-config pkgconf-pkg-config pkgconf
if ! command -v gcc >/dev/null 2>&1 && ! command -v clang >/dev/null 2>&1; then
    missing="$missing gcc"; pkgs_apt="$pkgs_apt build-essential"; pkgs_dnf="$pkgs_dnf gcc"; pkgs_pac="$pkgs_pac gcc"
fi
need ffmpeg ffmpeg ffmpeg ffmpeg
if command -v "$PYTHON" >/dev/null 2>&1 && ! "$PYTHON" -c 'import numpy' 2>/dev/null; then
    missing="$missing numpy"; pkgs_apt="$pkgs_apt python3-numpy"; pkgs_dnf="$pkgs_dnf python3-numpy"; pkgs_pac="$pkgs_pac python-numpy"
fi
if command -v pkg-config >/dev/null 2>&1; then
    pkg-config --exists x11 xrandr xi xcursor xinerama 2>/dev/null || {
        missing="$missing X11-dev-headers"
        pkgs_apt="$pkgs_apt libx11-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev"
        pkgs_dnf="$pkgs_dnf libX11-devel libXrandr-devel libXinerama-devel libXcursor-devel libXi-devel"
        pkgs_pac="$pkgs_pac libx11 libxrandr libxinerama libxcursor libxi"; }
    pkg-config --exists gl 2>/dev/null || {
        missing="$missing OpenGL-dev-headers"; pkgs_apt="$pkgs_apt libgl-dev"; pkgs_dnf="$pkgs_dnf mesa-libGL-devel"; pkgs_pac="$pkgs_pac mesa"; }
    pkg-config --exists alsa 2>/dev/null || {
        missing="$missing ALSA-dev"; pkgs_apt="$pkgs_apt libasound2-dev"; pkgs_dnf="$pkgs_dnf alsa-lib-devel"; pkgs_pac="$pkgs_pac alsa-lib"; }
fi
if [ -n "$missing" ]; then
    echo "Missing:$missing"
    echo "  Debian/Ubuntu: sudo apt install$pkgs_apt"
    echo "  Fedora:        sudo dnf install$pkgs_dnf"
    echo "  Arch:          sudo pacman -S$pkgs_pac"
    exit 1
fi
if ! ffmpeg -hide_banner -encoders 2>/dev/null | grep -q libvorbis; then
    echo "ffmpeg was built without libvorbis, which the sound packer needs. Install a full ffmpeg build."
    exit 1
fi

# ---- models: build/assets.c
mkdir -p build
if [ ! -f build/assets.c ] && [ "$PLACEHOLDERS" = 0 ] && [ ! -d raw/ubc ]; then
    echo "Fetching the prepared models from the web build ..."
    if "$PYTHON" - "$WASM_URL" build/outonparole.wasm <<'PY'
import sys, urllib.request
try:
    urllib.request.urlretrieve(sys.argv[1], sys.argv[2])
except Exception as e:
    print("download failed:", e); sys.exit(1)
PY
    then
        "$PYTHON" tools/pack.py --from-web-wasm build/outonparole.wasm \
            || { echo "could not extract the models; falling back to box placeholders"; rm -f build/assets.c; }
    else
        echo "Offline or blocked: building with box placeholder models (see docs/build.md, 'Model inputs')."
    fi
fi

# ---- build
make PYTHON="$PYTHON" linux-native
echo
ls -l dist/OutOnParole-linux
echo "Run: ./dist/OutOnParole-linux   (needs a graphical X11/XWayland session and OpenGL 3.3)"
[ "$RUN" = 1 ] && exec ./dist/OutOnParole-linux
exit 0
