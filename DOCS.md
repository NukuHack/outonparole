# Out on Parole: documentation

- [Building](#building)
- [Multiplayer](#multiplayer)
- [Release notes](#release-notes)
- [Performance](#performance)

## Building

### The short version

    cc -o nob nob.c
    ./nob

That is a complete build, and it needs only:

- A C compiler: GCC, Clang, or MinGW-w64 on Windows. (MSVC is not supported.)
- `git`, on the first build only, to fetch raylib and miniaudio into `raw/`. Without git, put them there yourself (see [Libraries in `raw/`](#libraries-in-raw)).
- **Linux only:** the X11 and OpenGL development headers raylib's window code needs:
  - Debian/Ubuntu: `sudo apt install build-essential git libx11-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev libgl-dev`
  - Fedora: `sudo dnf install gcc git libX11-devel libXrandr-devel libXinerama-devel libXcursor-devel libXi-devel mesa-libGL-devel`
  - Arch: `sudo pacman -S base-devel git libx11 libxrandr libxinerama libxcursor libxi mesa`

Running the game needs a desktop session with OpenGL 3.3 (X11 or XWayland on Linux). Sound goes through miniaudio, which finds
ALSA, PulseAudio or JACK at start-up; with none of them the game runs silent.

Everything below is optional. The default build uses simple box models and plays the sounds as they are.

### Options, and what each one needs

| Option | What it does | Needs |
| --- | --- | --- |
| *(default)* `--models=placeholder` | box models for cars, people, guns and the helicopter | nothing |
| `--models=web` | the real models, taken from the browser build's `.wasm` (SHA-256 checked) | `curl` |
| `--models=blender` | the real models, built from the source packs | Blender, plus the packs in `raw/` (below) |
| *(default)* `--pack=none` | model pack stored as it is | nothing |
| `--pack=lzma` | model pack LZMA-compressed: smaller exe (the box models shrink from 90 KB to 4 KB) | liblzma headers |
| *(default)* `--audio=raw` | the `.ogg` files embedded as they are | nothing |
| `--audio=ffmpeg` | sounds decoded and re-encoded as two vorbis streams: about 215 KB instead of 607 KB | `ffmpeg` built with libvorbis |
| `--pack=auto`, `--audio=auto` | use the compression only if it is installed, otherwise fall back to the default | nothing |
| `--best` | `--pack=auto --audio=auto` | nothing |

`--models=web` never needs `--pack`, because the browser pack arrives already compressed. Examples:

    ./nob --models=web                # real models, nothing to install but curl
    ./nob --best                      # box models, compressed with whatever is installed
    ./nob --models=web --audio=ffmpeg # real models and the small sound bank
    ./nob release --best              # stripped release build, everything that is available

Settings are **remembered** in `build/` (`models.stamp`, `audio.stamp`), so give them once and later `./nob` runs reuse them.
Changing an option regenerates only what it affects. `./nob clean` forgets them. If you put your own `build/assets.c` there
and give no `--models`, it is left alone.

Install hints for the optional pieces: liblzma headers are `liblzma-dev` (Debian/Ubuntu), `xz-devel` (Fedora), `xz` (Arch,
Homebrew), `mingw-w64-x86_64-xz` (MSYS2). ffmpeg with libvorbis is the normal `ffmpeg` package on Linux and `ffmpeg-full` on
Homebrew (`FFMPEG=/path/to/ffmpeg` if it is not on `PATH`). `WASM_URL` overrides where `--models=web` downloads from.
If `./nob` says an option's requirement is missing, nothing has been changed; install it or drop the option.

### Commands

| Command | What it does |
| --- | --- |
| `./nob` or `./nob run` | build and start the game (`./nob run -- --fast` passes arguments on) |
| `./nob build` | build only |
| `./nob release` | optimised, stripped build without the dev overlays |
| `./nob windows` | cross-compile `OutOnParole.exe` with `x86_64-w64-mingw32-gcc` |
| `./nob viewer` | model viewer |
| `./nob relay` | build the multiplayer relay (`build/tools/relay`) |
| `./nob test` | loopback network checks; `./nob test PATH_TO_GAME` also runs the two-client lobby test (use `xvfb-run` on a headless machine) |
| `./nob clean` | delete `build/` and the game binary (`raw/` stays) |
| `./nob help` | the option and requirement list |

`CC=clang ./nob` picks a different compiler. On Windows run it from an MSYS2 MinGW64 shell (or any shell with `gcc` on `PATH`).
Options work with every command that builds the game.

### Libraries in `raw/`

`raw/` is ignored by git. To work offline, place the sources there before building:

- `raw/raylib/`: raylib at commit `02566453880e06bec97f5b8160fa6fe1e98397ca` (the checkout must contain `src/raylib.h`).
- `raw/miniaudio/miniaudio.h`: miniaudio 0.11.24.

### Real models with Blender

`--models=blender` runs scripts inside Blender (`tools/blender/`), using Blender's own Python and NumPy, so no separate Python is
installed. Put the source packs here:

- `raw/cars/`: the eight prepared `car_*.glb` files (sedan, compact, hatchback, minivan, pickup, suv, wagon, offroad). `CAR_MODELS` points elsewhere.
- `raw/ual/Universal Animation Library[Standard]/Unreal-Godot/UAL1_Standard.glb`
- `raw/ubc/Universal Base Characters[Standard]/`, with the `Base Characters/Godot - UE` and `Hairstyles/Rigged to Head Bone/glTF (Godot -Unreal)` folders
- `raw/guns/OBJ/`: the Pistol_1, SubmachineGun_1 and Shotgun_1 models and their materials
- `raw/heli/heli.glb`: the police helicopter

then run `./nob --models=blender` (`BLENDER=/path/to/blender` if it is not on `PATH`). The intermediate `build/*.npz` files are
reused until their script changes. With `--pack=lzma` Blender's Python must include its `lzma` module (the official builds do).

### How the pieces fit

- `nob.c`: the build script. `tools/gen/`: the C generator it builds (box models, wasm import, sound bank, icon). Compiled with
  `-DHAVE_LZMA -llzma` only for `--pack=lzma`.
- `src/out.c`: the audio device (miniaudio). The mixer in `src/audio.c` renders 44.1 kHz stereo blocks and `out.c` plays them.
- Model pack: five sections. The top bit of the first word says whether they are stored as they are or LZMA-compressed; the decoder
  in `src/pack.c` handles both, so the exe runs either kind.
- Sounds: `name.ogg`, `name_2.ogg`, ... in `assets/sfx` are variants of the sound whose name matches the `S_*` enum in `src/game.h`
  (`v_*` are voice lines). Plain: every file is embedded and decoded once at start-up with raylib's bundled stb_vorbis. With
  `--audio=ffmpeg`: one vorbis stream per bank. `src/audio.c` loads either shape.
- Not brought back from earlier releases: the trimmed raylib and the LZMA-packed shaders. A stripped `./nob release` build is
  about 2.5 MB by default and about 2.0 MB with `--best`.
- The dev option `--record FILE.mp4` calls `ffmpeg` to mux video and audio; the game and the build do not need it.

## Multiplayer

Up to eight players can share one city. The host publishes traffic and time of day; each player keeps missions, jobs, garage and
progress locally, and the multiplayer save is separate from the solo checkpoint (**Pause → Save Game**). Remote cars are visual
replicas, so collisions and damage stay local. **F3** summons a personal car.

### Direct connection

A reachable host chooses **Multiplayer → Host lobby**, then **Enter city**. Friends on the same network choose **Find LAN lobby**,
or **Join by address** and type the host's IPv4 address. The default port is UDP 39721 (`--net-port` changes it in the game).

### Private relay

If the host cannot accept inbound connections (CGNAT, strict firewall), run the relay on a machine with a reachable public IPv4
address and UDP 39721 open. It is one C file with no dependencies:

    ./nob relay
    build/tools/relay --advertise YOUR_RELAY_IPV4

The relay prints a private invite. The host pastes it into **Host via relay** and chooses **Enter city**; friends paste it into
**Join via relay**. Only the relay needs to accept incoming traffic. It serves one room, expires idle connections, forwards only
Out on Parole datagrams, and `--port` changes its port. Keep the invite inside your group and run the relay on a server you trust.
There is no hosted public relay.

### Protocol and tests

The network layer is a nonblocking IPv4 UDP socket with a fixed-length protocol: explicit version, big-endian fields, endpoint and
ID checks, a retried handshake, ping/reply, expiry and a best-effort disconnect. The host is authoritative for the session and
broadcasts versioned snapshots; stale snapshots are dropped. There is no authentication or encryption, and no NAT traversal beyond
the relay. `./nob test` runs the loopback checks (handshake, latency, disconnect, version mismatch, busy host, stale heartbeat,
malformed length, port conflict, eight-slot lobby admission and slot reuse). `tools/net_probe.c` is a stand-alone probe:
`net_probe host 39581` and `net_probe join 127.0.0.1 39581`.

## Release notes

### 2.3.0: multiplayer free roam

- Private eight-player lobbies: host, discover on the LAN, or join by IPv4 address, also mid-session. A relay invite works across networks.
- Remote players and cars with name tags, a lobby roster and per-guest latency. Buffered snapshots smooth remote motion.
- Personal car on **F3**; separate multiplayer checkpoint, garage and progress.

### 2.2.0

- Stronger reverse, softer body roll and pitch; revised paint shading; three respray points ($55) that the map can route to.
- Startup screen with initialisation stages; larger map and minimap symbols, with names on hover.
- Streetlights and moving lights use a compact spatial lookup (see Performance).
- An early **In Development** multiplayer screen and the UDP probe.

### 2.1.0

- Tires keep lateral grip under acceleration across all ten vehicles; reverse is about 30% stronger; headlights follow the real lens positions.
- Shadows follow the player and stay steady while the camera turns; the sky is drawn only where it shows; signal arms, lenses and streetlights reworked.
- Garage inventory belongs to its checkpoint; shared window, graphics, audio, camera and FPS-counter settings; map pan, zoom and waypoints; optional sandbox cheats.

### 2.0.0: first packaged release of the fork

- Retuned driving for all ten vehicle types, progressive braking, horn (**E**) and headlights (**H**), smoother camera.
- City repairs, daytime lighting and fog, a day cycle of about seven minutes, native-resolution graphics presets.
- Minimap and full map with road routes to objectives, fares and waypoints; deep water; world bounds.
- New Game / Continue / Settings / Controls / Credits, explicit saves with death and arrest recovery, a two-car garage, more stable engine audio with separate volume controls.
- New neon coastal icon (the car silhouette adapts the MIT-licensed Tabler icon).

## Performance

Measured on an Intel Core i7-3770 with an NVIDIA GTX 760 (2 GB) on Windows, VSync off, with identical replayed input and one fixed
simulation step per frame. These describe those routes and settings only; weaker hardware and Linux GPUs were not covered.

| Version | Scene | Average FPS |
| --- | --- | ---: |
| 2.1 (1600×900, High) | daytime walking, 2.0 → 2.1 | 59.9 → 187.3 |
| 2.1 (1600×900, High) | daytime driving, 2.0 → 2.1 | 56.6 → 178.9 |
| 2.1 (1600×900, High) | night driving, 2.0 → 2.1 | 48.4 → 80.4 |
| 2.1 (1600×900, Medium) | night driving, 2.0 → 2.1 | 58.3 → 106.0 |
| 2.2 (1920×1080, High) | walking at 23:00, 2.1 → 2.2 | 78.0 → 122.6 |
| 2.2 (1920×1080, High) | driving at 23:00, 2.1 → 2.2 | 65.8 → 105.3 |

Daytime scenes at 1080p stayed around 152 to 158 FPS in 2.2, so the gain there came from the night lighting. The full tables
(1% and 0.1% lows, GPU milliseconds, draw counts) are in this repository's history under `docs/`.

### Measuring a change

`OOP_BENCH=N` prints the render time of every frame (`bench_frame INDEX MS`, after a `glFinish`) and the average over N frames
when the game renders from a script. A repeatable setup that needs no GPU or display: scripted camera positions, one `shot` per
view, run under `xvfb-run` with `LIBGL_ALWAYS_SOFTWARE=1 LP_NUM_THREADS=1`, then compare the screenshots of two builds pixel by
pixel. Software GL is a proxy (it exaggerates fill-rate work such as shadow rasterisation), so confirm GPU-side changes on real
hardware too. A change that must not alter the image should come out at 60 dB PSNR or better.

### Where the frame goes

In that setup the shadow pass and the main world pass are about 95% of the frame; characters, cars, sky, water and post processing
are a few percent each, and the simulation costs about 0.15 ms per tick. Shadow casters are drawn in two steps: opaque triangles
with a depth-only program (no fragment shader), then only the alpha-tested ones (leaves, fences) with the texture lookup.

