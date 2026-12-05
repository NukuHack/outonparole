CC      := clang
# PYTHON is only for the Blender model pipeline (tools/pack.py, used when raw/ubc exists); everything else is C
PYTHON  ?= python3
HOST_OS := $(shell uname -s)
# the build tool (tools/mk): generators, raylib trimming, size check. built with the host compiler
HOSTCC  ?= cc
MK      ?= build/mk
MK_LIBS ?= -llzma -lz -lm
MK_FLAGS := -std=gnu11 -O2 -Wall -Wextra -ffp-contract=off
ifeq ($(HOST_OS),Darwin)
MK_FLAGS += -I/opt/homebrew/include -L/opt/homebrew/lib
endif
ifneq (,$(findstring MINGW,$(HOST_OS))$(findstring MSYS,$(HOST_OS)))
MK_FLAGS += -D__USE_MINGW_ANSI_STDIO=1
endif
# target the macOS the game is built on, so Homebrew's raylib (built for that release) links without warnings
MACOS_MIN ?= $(shell sw_vers -productVersion 2>/dev/null | cut -d. -f1).0
# raylib's own source (glad, stb_vorbis) at the version Homebrew installed
RAYLIB_TAG ?= $(shell brew list --versions raylib 2>/dev/null | awk '{ sub(/_.*/, "", $$2); print $$2 }')
CFLAGS  := -std=c11 -O2 -g -Wall -Wextra -Wno-missing-field-initializers -Wno-unused-parameter \
           -mmacosx-version-min=$(MACOS_MIN) -I/opt/homebrew/include -Iraw/raylib/src
LDLIBS  := /opt/homebrew/lib/libraylib.a -framework OpenGL -framework Cocoa -framework IOKit \
           -framework CoreVideo -framework CoreAudio -framework AudioToolbox -framework QuartzCore

SRC := $(wildcard src/*.c)
HEADERS := $(wildcard src/*.h)

GEN := build/assets.c build/sfx.c build/game_icon.c

$(MK): $(wildcard tools/mk/*.c tools/mk/*.h)
	@mkdir -p "$(@D)"
	$(HOSTCC) $(MK_FLAGS) $(wildcard tools/mk/*.c) -o $@ $(MK_LIBS)

outonparole: $(SRC) $(HEADERS) $(GEN) | raw/raylib/src/raylib.h
	$(CC) $(CFLAGS) $(SRC) $(GEN) -o $@ $(LDLIBS)

# the real models need blender and the source packs in raw/; without them, simple box placeholders
# depends on the generator sources, not the tool binary: rebuilding the tool must not replace an imported model pack
build/assets.c: tools/mk/pack.c tools/mk/meshenc.c tools/mk/meshenc.h tools/pack.py tools/meshenc.py tools/carlook.py tools/gltfio.py tools/bl.py $(wildcard tools/prep_*.py) | $(MK) build/.deps-ok
	@mkdir -p build
	if [ -d raw/ubc ]; then "$(PYTHON)" tools/pack.py; else $(MK) pack --placeholder; fi

build/sfx.c: tools/mk/packsfx.c src/game.h $(wildcard assets/sfx/*.ogg) | $(MK) build/.deps-ok
	$(MK) pack-sfx

# raylib source: Homebrew's version on macOS, otherwise the commit the release builds are tested with
RAYLIB_COMMIT ?= 02566453880e06bec97f5b8160fa6fe1e98397ca
raw/raylib/src/raylib.h:
	@mkdir -p raw
	@if [ -n "$(RAYLIB_TAG)" ]; then \
	    git -c advice.detachedHead=false clone --depth 1 --branch $(RAYLIB_TAG) https://github.com/raysan5/raylib.git raw/raylib; \
	else \
	    git init -q raw/raylib && git -C raw/raylib remote add origin https://github.com/raysan5/raylib.git \
	    && git -C raw/raylib fetch -q --depth 1 origin $(RAYLIB_COMMIT) && git -C raw/raylib -c advice.detachedHead=false checkout -q FETCH_HEAD; \
	fi

# the dev build's one-time installs on macOS (see README); skipped elsewhere, e.g. in the linux container.
# the generators wait for build/.deps-ok, so the check runs once; `make deps` runs it again
define DEPS_CHECK
[ "$$(uname)" = Darwin ] || exit 0; ok=1; \
[ -f /opt/homebrew/lib/libraylib.a ] || { echo "missing raylib: brew install raylib"; ok=0; }; \
printf '#include <lzma.h>\n#include <zlib.h>\nint main(void){return 0;}\n' | $(HOSTCC) $(MK_FLAGS) -x c - -o /dev/null 2>/dev/null || { echo "missing liblzma/zlib headers: brew install xz"; ok=0; }; \
f=ffmpeg; [ -x /opt/homebrew/opt/ffmpeg-full/bin/ffmpeg ] && f=/opt/homebrew/opt/ffmpeg-full/bin/ffmpeg; \
$$f -hide_banner -encoders 2>/dev/null | grep -q libvorbis || { echo "missing ffmpeg with libvorbis: brew install ffmpeg-full"; ok=0; }; \
[ $$ok = 1 ]
endef

deps:
	@$(DEPS_CHECK)

build/.deps-ok:
	@$(DEPS_CHECK)
	@mkdir -p build && touch $@

size: outonparole
	@strip -o build/stripped outonparole && ls -l build/stripped | awk '{print $$5, "bytes stripped"}'

clean:
	rm -rf build/*.o build/stripped outonparole

viewer: tools/viewer.c src/pack.c src/game.h build/assets.c
	mkdir -p build/view
	$(CC) $(CFLAGS) -Isrc tools/viewer.c src/pack.c build/assets.c -o build/viewer $(LDLIBS)
	./build/viewer

assets:
	"$(PYTHON)" tools/pack.py --force   # the Blender step: needs Python with NumPy and Blender (docs/build.md)

.PHONY: size clean viewer assets deps

# release builds: raylib from source (mk rl), one stripped file per target
OPT := -Os
REL = -std=gnu11 $(OPT) -flto -ffunction-sections -fno-unwind-tables -fno-asynchronous-unwind-tables \
       -fno-stack-protector -DRELEASE -w -Isrc -Iraw/raylib/src
REL_SRC := $(filter-out src/render.c src/fx.c,$(SRC)) build/rel/render.c build/rel/fx.c build/rel/shaders.c $(GEN)

build/rel/shaders.c: tools/mk/shaders.c src/render.c src/fx.c | $(MK)
	@mkdir -p build/rel
	$(MK) shaders build/rel src/render.c src/fx.c

# every gl* name the game source mentions; the glad trim in mk rl keeps exactly those (plus raylib's own)
build/gl.used: $(SRC)
	@mkdir -p build
	@grep -ohE '\b(GLAD_)?gl[A-Z][A-Za-z0-9_]*' $(SRC) | sort -u > $@.tmp; cmp -s $@.tmp $@ && rm $@.tmp || mv $@.tmp $@

build/rl-%/libraylib.a: tools/mk/rl.c tools/mk/glfwmap.c tools/mk/gladtrim.c build/gl.used $(wildcard raw/raylib/src/raylib.h) | $(MK) raw/raylib/src/raylib.h
	$(MK) rl $*

dist/OutOnParole-mac: OPT := -Oz
dist/OutOnParole-mac: $(SRC) $(HEADERS) $(GEN) build/rel/shaders.c build/rl-mac/libraylib.a
	@mkdir -p dist
	clang -arch arm64 -mmacosx-version-min=12.0 -fdata-sections $(REL) $(REL_SRC) build/rl-mac/libraylib.a -o $@ \
	    -Wl,-dead_strip -framework OpenGL -framework Cocoa -framework IOKit -framework CoreVideo \
	    -framework CoreAudio -framework AudioToolbox -framework QuartzCore
	strip -x $@
	codesign -s - -f $@

# Keep the original Homebrew cross-compiler on macOS. MinGW also compiles the sources directly.
WIN_GCC ?= x86_64-w64-mingw32-gcc
WIN_AR ?= x86_64-w64-mingw32-gcc-ar
WIN_RES ?= x86_64-w64-mingw32-windres
WIN_EXE ?= dist/OutOnParole.exe
WIN_RAYLIB_LTO ?= -flto
ifeq ($(HOST_OS),Darwin)
WINCC ?= clang --target=x86_64-w64-mingw32 -isystem /opt/homebrew/opt/mingw-w64/toolchain-x86_64/x86_64-w64-mingw32/include
else
WINCC ?= $(WIN_GCC)
endif
export WIN_GCC WIN_AR WIN_RAYLIB_LTO
WINFLAGS := -std=gnu11 -Oz -ffunction-sections -fno-unwind-tables -fno-asynchronous-unwind-tables -fno-stack-protector -DRELEASE -w -Isrc -Iraw/raylib/src
WINOBJ := $(addprefix build/win/,$(notdir $(REL_SRC:.c=.o)))

# The shader generation step writes all three sources. An implicit rule
# can otherwise see src/render.c and src/fx.c first on a clean build.
build/win/render.o build/win/fx.o build/win/shaders.o: build/win/%.o: build/rel/shaders.c $(HEADERS) Makefile
	@mkdir -p build/win
	$(WINCC) $(WINFLAGS) -c build/rel/$*.c -o $@
build/win/%.o: src/%.c $(HEADERS)
	@mkdir -p build/win
	$(WINCC) $(WINFLAGS) -c $< -o $@
build/win/%.o: build/%.c
	@mkdir -p build/win
	$(WINCC) $(WINFLAGS) -c $< -o $@

build/oop.ico: assets/icon.svg tools/mk/icon.c | $(MK)
	@mkdir -p build
	$(MK) icon $< $@

build/game_icon.c: assets/icon.svg tools/mk/icon.c | $(MK)
	@mkdir -p build
	$(MK) icon $< $@

build/win/icon.o: tools/windows.rc build/oop.ico
	@mkdir -p build/win
	$(WIN_RES) -i $< -o $@

$(WIN_EXE): $(WINOBJ) build/win/icon.o build/rl-win/libraylib.a Makefile
	@mkdir -p "$(@D)"
	$(WIN_GCC) $(WINOBJ) build/win/icon.o build/rl-win/libraylib.a -o $@ \
	    -static -mwindows -Wl,--gc-sections,--no-insert-timestamp -s -lopengl32 -lgdi32 -lwinmm -lshell32 -lws2_32

# native linux: clang+lld when installed (smallest binary), else plain gcc. Force with LINUX_TOOLCHAIN=gcc|clang
LINUX_TOOLCHAIN ?= $(if $(and $(shell command -v clang 2>/dev/null),$(shell command -v ld.lld 2>/dev/null),$(shell command -v llvm-ar 2>/dev/null)),clang,gcc)
export LINUX_TOOLCHAIN
ifeq ($(LINUX_TOOLCHAIN),clang)
dist/OutOnParole-linux: OPT := -Oz
LINUX_LINK = clang -fno-pie -fdata-sections $(REL) $(REL_SRC) build/rl-linux/libraylib.a -o $@ \
    -fuse-ld=lld -no-pie -Wl,--gc-sections -Wl,--build-id=none -s -lm -lpthread -ldl -lrt
else
LINUX_LINK = gcc -fno-pie -fdata-sections $(REL) $(REL_SRC) build/rl-linux/libraylib.a -o $@ \
    -no-pie -Wl,--gc-sections -Wl,--build-id=none -s -lm -lpthread -ldl -lrt
endif
dist/OutOnParole-linux: $(SRC) $(HEADERS) $(GEN) build/rel/shaders.c build/rl-linux/libraylib.a
	@mkdir -p dist
	$(LINUX_LINK)

mac: dist/OutOnParole-mac
win: $(WIN_EXE)
linux-native: dist/OutOnParole-linux

# the linux build runs inside an x86_64 ubuntu container (colima); raylib's linux objects are built there too
linux: $(SRC) $(HEADERS) $(GEN)
	@docker image inspect oop-linux >/dev/null 2>&1 || docker build --platform linux/amd64 -t oop-linux -f tools/linux.Dockerfile tools
	docker run --rm --platform linux/amd64 -v "$(CURDIR):/w" -w /w oop-linux make MK=build/mk-linux dist/OutOnParole-linux

SIZE_LIMIT ?= 1500000
SIZE_EXE ?= dist/OutOnParole.exe
# Pass any files that must accompany this executable, including license notices.
SIZE_FILES ?=
check-size: | $(MK)
	$(MK) check-size --limit "$(SIZE_LIMIT)" "$(SIZE_EXE)" $(SIZE_FILES)

dist: | $(MK)
dist: mac win linux
	@for exe in dist/OutOnParole-mac "$(WIN_EXE)" dist/OutOnParole-linux; do \
	    $(MK) check-size --limit "$(SIZE_LIMIT)" "$$exe" || exit $$?; \
	done

# a native arm64 linux box with a virtual display, for testing while the mac's screen is locked
build/oop-test: $(SRC) $(HEADERS) $(GEN) build/rel/shaders.c build/rl-linuxtest/libraylib.a
	gcc -std=gnu11 -O2 -g -w -Iraw/raylib/src $(REL_SRC) build/rl-linuxtest/libraylib.a -o $@ -no-pie -lm -lpthread -ldl -lrt

testbox: $(SRC) $(HEADERS) $(GEN)
	@docker image inspect oop-test >/dev/null 2>&1 || docker build -t oop-test -f tools/test.Dockerfile tools
	docker run --rm -v "$(CURDIR):/w" -w /w oop-test make MK=build/mk-linux build/oop-test

.PHONY: mac win linux linux-native dist testbox check-size

# ---- the relay and the network checks (POSIX; plain C, no build tool needed)
NETDIR := build/tools
NETCC  := $(HOSTCC) -std=gnu11 -O2 -Wall -Wextra -Werror

relay: $(NETDIR)/relay

$(NETDIR)/relay: tools/relay.c
	@mkdir -p $(NETDIR)
	$(NETCC) $< -o $@

$(NETDIR)/net_probe: tools/net_probe.c tools/net_session.c tools/net_session.h
	@mkdir -p $(NETDIR)
	$(NETCC) tools/net_session.c tools/net_probe.c -o $@

$(NETDIR)/net_lobby: tools/net_lobby_probe.c src/netplay.c src/netplay.h
	@mkdir -p $(NETDIR)
	$(NETCC) -Isrc src/netplay.c tools/net_lobby_probe.c -o $@

$(NETDIR)/%: tools/%.c tools/testutil.h
	@mkdir -p $(NETDIR)
	$(NETCC) $< -o $@

# loopback UDP handshake and lobby checks (what CI runs); no game binary needed
check-net: $(NETDIR)/net_probe $(NETDIR)/net_test $(NETDIR)/net_lobby $(NETDIR)/test_lobby
	$(NETDIR)/net_test $(NETDIR)/net_probe
	$(NETDIR)/test_lobby $(NETDIR)/net_lobby

# two muted games in one lobby; GAME=dist/OutOnParole-linux-x64. run under xvfb-run on a headless box;
# OOP_TEST_SCALE=N stretches the waits on a slow machine
check-multiplayer: $(NETDIR)/test_multiplayer $(NETDIR)/relay
	$(NETDIR)/test_multiplayer "$(GAME)"
	$(NETDIR)/test_multiplayer "$(GAME)" --relay

.PHONY: relay check-net check-multiplayer
