# Build from source

## Prerequisites and targets

Run GNU Make from the project root. The release uses the raylib source tree in
`raw/raylib`, including its bundled GLFW and OpenGL loader. Use Python 3 with
NumPy for model packing and FFmpeg with libvorbis for audio packing. Both
packers generate C sources under `build/`; the game links their data into the
executable.

The Windows build was tested with raylib 6.2
(`02566453880e06bec97f5b8160fa6fe1e98397ca`), GNU Make 4.4.1 and GCC 16.2.

- Windows (MSYS2 MINGW64 shell): install GNU Make and MinGW-w64 GCC 12 or
  newer, then run `make win`. The output is `dist/OutOnParole.exe`.
  `WIN_GCC`, `WIN_AR`, `WINCC`, and `WIN_RES` override the default tools. With
  w64devkit, run `make win WIN_RAYLIB_LTO=` because its GCC omits LTO.
  Use `WIN_EXE=dist/windows-x64/OutOnParole.exe` to build beside a running copy.
- Linux (x86-64), native, no Docker: run `mkdir -p build && cc -o build/build-linux tools/build-linux.c && build/build-linux`
  from the repository root. It checks
  for the build dependencies and prints the matching `apt`, `dnf` or `pacman`
  command if any are missing, fetches raylib into `raw/raylib` (the tested
  commit), downloads the models from the web build (see Model inputs), and
  runs `make linux-native`. The output is `dist/OutOnParole-linux`.
  Options: `--placeholders` (skip the download and use box models) and
  `--run` (start the game afterwards). The compiler is Clang with LLD when
  both are installed, otherwise plain GCC; force one with
  `LINUX_TOOLCHAIN=gcc` or `clang`. Needs make, git, curl, GCC or Clang,
  pkg-config, ffmpeg with libvorbis, and the liblzma, zlib, X11, OpenGL and
  ALSA development packages. Running the game needs an X11 or XWayland
  session with OpenGL 3.3. `make linux` still builds in Docker if you prefer.
- macOS: `make` uses the existing Homebrew raylib development setup.
  `make mac` builds the arm64 release. `make dist` builds all three releases
  from the macOS cross-build environment.

The build tooling is plain C. `make` compiles it once, with the host C compiler
(`HOSTCC`, default `cc`), into `build/mk` from `tools/mk/`; it needs the
liblzma and zlib development headers (`brew install xz` on macOS, `liblzma-dev
zlib1g-dev` on Debian/Ubuntu, `mingw-w64-x86_64-xz mingw-w64-x86_64-zlib` in
MSYS2). `build/mk` generates the shader, gamepad, icon, model and sound data,
trims and builds raylib (`mk rl`), and checks the release size (`mk check-size`).
Python 3 with NumPy and Blender are needed only to regenerate the prepared
models from the source packs (`make assets`, below); `make PYTHON=/path/to/python3`
selects the interpreter, and `BLENDER` names the Blender executable if it is
outside `PATH`. The source archive includes the Ogg files under `assets/sfx`.

`make check-net` builds and runs the loopback network checks, and `make relay`
builds the private relay (`build/tools/relay`). The network programs in
`tools/` are POSIX C; the relay also builds on Windows (see `docs/relay.md`).

### Model inputs

The public source archive omits the prepared models and `build/assets.c`.
To recreate the local build, obtain the verified
[browser binary](https://outonparole-web.vercel.app/outonparole.wasm) and run
`make build/mk && build/mk pack --from-web-wasm /path/to/outonparole.wasm`. The tool
verifies the binary's SHA-256 and extracts its embedded model data unchanged.
All five sections match the desktop loader. The browser build's exact
equivalence to the original desktop model pack is unverified.

If you have the author's `build/assets.c` from the same source revision,
place it in `build/` and run `touch build/assets.c`. To regenerate it from
the prepared model files, arrange them as follows and run `make assets`.

- `raw/cars/` contains the eight prepared `car_*.glb` files
  (sedan, compact, hatchback, minivan, pickup, SUV, wagon, offroad).
  Set `CAR_MODELS` to use a different directory. The credited Sketchfab
  download requires the original preparation step before these scripts
  can use it.
- `raw/ual/Universal Animation Library[Standard]/Unreal-Godot/` contains
  `UAL1_Standard.glb`.
- `raw/ubc/Universal Base Characters[Standard]/` contains the
  `Base Characters/Godot - UE` and
  `Hairstyles/Rigged to Head Bone/glTF (Godot -Unreal)` folders with their
  glTF files and sidecars.
- `raw/guns/OBJ/` contains the Pistol_1, SubmachineGun_1 and Shotgun_1
  models and their materials. Put the helicopter at `raw/heli/heli.glb`.

### Release size

Run `make check-size SIZE_EXE=dist/OutOnParole.exe` after building a release.
Pass any accompanying files in `SIZE_FILES`, including required notices,
to measure the complete distribution. The check reports both sizes in bytes,
warns above 1,000,000 bytes and fails at 1,500,000 bytes by default.
Set `SIZE_LIMIT` to enforce a different limit.
