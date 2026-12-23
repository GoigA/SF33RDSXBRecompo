# SF33RDSXBRecompo

[![Latest Release](https://img.shields.io/github/v/release/GoigA/SF33RDSXBRecompo?label=release)](https://github.com/GoigA/SF33RDSXBRecompo/releases/latest)
[![Total Downloads](https://img.shields.io/github/downloads/GoigA/SF33RDSXBRecompo/total?label=downloads)](https://github.com/GoigA/SF33RDSXBRecompo/releases)
[![Online Players](https://img.shields.io/endpoint?url=https%3A%2F%2Fraw.githubusercontent.com%2FGoigA%2FSF33RDSXBRecompo%2Fonline-stats%2Fbadge-players.json)](http://sf33rdsxb.duckdns.org:33135/)
[![Online Matches](https://img.shields.io/endpoint?url=https%3A%2F%2Fraw.githubusercontent.com%2FGoigA%2FSF33RDSXBRecompo%2Fonline-stats%2Fbadge-matches.json)](http://sf33rdsxb.duckdns.org:33135/)
[![Relay Server](https://img.shields.io/endpoint?url=https%3A%2F%2Fraw.githubusercontent.com%2FGoigA%2FSF33RDSXBRecompo%2Fonline-stats%2Fbadge-relay.json)](http://sf33rdsxb.duckdns.org:33135/)

Native port of Street Fighter III: 3rd Strike, built from the Xbox version, for Linux and Windows (x86-64) and Android (arm64).

This repository is a continued community fork at [GoigA/SF33RDSXBRecompo](https://github.com/GoigA/SF33RDSXBRecompo), based on Anthony Maniatopoulos's original [Manya3084/SF33RDSXBRecompo](https://github.com/Manya3084/SF33RDSXBRecompo) and [3s-decomp-ogxb](https://github.com/Manya3084/3s-decomp-ogxb).

What this fork adds on top of upstream v1.21:

- XDVDFS import support for repacked XISO images whose directory tables are not padded to 2048-byte sector multiples
- 64-bit Windows disc I/O (`sf_file_size` and `sf_pread64`), Windows path support in `sf_mkdir_p` and `sf_rm_rf`, and 16 MiB progress updates for large copies
- Android import file descriptor error handling and cleanup (`s_doc_fd`)
- Runtime OS page size detection in `src/port/history.c` for Android 15/16 devices with 16 KB pages
- Customizable Android touch controls with L/R triggers, gamepad auto-hide, scaling, opacity, and haptics
- Dual-stack IPv6 netplay (`IPV6_V6ONLY=0`) with strict UDP packet validation and `PK_HELLO` rate limiting
- Online relay server (`sf33-relay`) with 4-character room codes, online lobby browser, UDP hole punching, persistent anonymized player/match stats dashboard (`/`, `/stats.json`), and Raspberry Pi 3B deployment ([server/README.md](server/README.md))
- In-game `PORT SETTINGS` menu, `PERF HUD` (FPS and netplay RTT/delay/rollback overlay, `F3` shortcut), offline input history, Android touch rescue gesture (3-finger hold), and touch macros (`3P`/`3K`/`TH`/`OH`)
- Automated Linux, Windows, Android, and `sf33-relay` release builds plus PR CI with ASan/UBSan and libFuzzer harnesses

![The title screen](docs/images/title.png)

The game logic is the C of [3s-decomp-ogxb](https://github.com/Manya3084/3s-decomp-ogxb), compiled for x86-64. Everything the Xbox provided under it is written natively here: SDL3 for the window, input and timing, a Vulkan renderer for the game's draws (OpenGL 3.3 where Vulkan is missing), OpenAL for sound, plain files for the disc archive, and SQLite for the saves. No Xbox code is built. There is no Xbox heap, XDK, xboxkrnl, D3D8, CRI middleware, XACT or XOnline dependency. The XBE is read once, at import, for the sound effects' cue tables; nothing from the disc is in this repository. [docs/porting.md](docs/porting.md) describes how the pieces fit.

## Status

Working:

- the boot logos, the opening and attract demos, the title screen and menus
- Arcade, character select, and fights, including the attract-loop fights
- music: the ADX and AIX tracks, decoded natively and streamed through OpenAL
- sound effects and voices: the game's XACT cue banks played on OpenAL (PCM and Xbox ADPCM waves, loops, envelopes, fades, panning, the pitch LFO's vibrato)
- saves (system settings, button directions, and ten replay slots) in `data/save/game.sqlite`, picked on the game's REPLAY screens
- the keyboard and SDL3 gamepads, with retail's join-by-Start, and a keyboard page in BUTTON CONFIG for rebinding the keys
- windowed, borderless or fullscreen, the resolution, the aspect ratio and the picture filter, set in SCREEN ADJUST, paced to the CPS-3 rate (59.599491 frames a second); the 448-line game area fills the window's height
- Vulkan, or OpenGL 3.3 when Vulkan is missing (`SF_RENDERER=opengl` picks it)
- the game at the CPS-3 rate (59.599491 Hz) on one thread, with the drawing on a render thread and the disc reads and sound decoding on worker threads ([docs/porting.md](docs/porting.md#threads))
- EXIT GAME in the mode menu (retail's SELECT GAME), which quits cleanly
- versus over the network, with rollback, between any of the builds (a phone against a PC too): NETWORK in the mode menu, where Xbox Live was. A game on the same network is listed, or you call an address ([Network](#network))
- GAME OPTION's LANGUAGE: ENGLISH, or JAPANESE as a Japanese Xbox ran the game (its text, names and CPU). It asks, and restarts into the one you pick

## Download

The [releases](https://github.com/GoigA/SF33RDSXBRecompo/releases) have a Windows, a Linux and an Android package. None has any game data: the game imports your own Xbox disc the first time it starts (see [Running](#running)).

**Windows** (64-bit Windows 10 or 11):

1. Download `sf33rdsxb-windows-x86_64.zip` and unzip the whole folder somewhere you can write to, such as Documents or the Desktop. Not Program Files: the game keeps its data and saves next to `sf33rdsxb.exe`.
2. Run `sf33rdsxb.exe`. The program is not signed, so Windows may say "Windows protected your PC": click More info, then Run anyway.
3. Pick your Xbox disc image, zip or 7z in the window that opens.

It needs a graphics driver with Vulkan or OpenGL 3.3. The DLLs it uses are in the folder.

**Linux** (glibc 2.39 or newer: Ubuntu 24.04, Debian 13, Fedora 40 or later):

1. Install OpenAL, libarchive and the Vulkan loader:
   - Ubuntu/Debian: `sudo apt install libopenal1 libarchive13t64 libvulkan1`
   - Fedora: `sudo dnf install openal-soft libarchive vulkan-loader`
   - Arch: `sudo pacman -S openal libarchive vulkan-icd-loader`
2. Unpack `sf33rdsxb-linux-x86_64.tar.gz` and run `./sf33rdsxb` in it. SDL3 is included (`lib/`).

**Android** (arm64, Android 8.0 or newer, with Vulkan):

1. Download `sf33rdsxb-android-arm64.apk` on the phone and open it; allow installs from that source when Android asks.
2. Open **3rd Strike** and tap the screen to pick your Xbox disc: an `.iso`, `.zip` or `.7z` (a folder cannot be picked on Android). The game is imported into the app's own storage (`Android/data/io.github.goiga.sf33rdsxb/files`).
3. Play with the on-screen controls (the d-pad left, X Y WH over A B BK right, BACK, START, L, and R at the top), or a USB or Bluetooth gamepad. OPTION -> SCREEN ADJUST has ORIENTATION (landscape or portrait, held whichever way the phone turns) and TOUCH PAD (the on-screen controls on or off).

On-screen controls hide when a gamepad is connected (`SF_TOUCH_AUTOHIDE=0` keeps them visible). `SF_TOUCH_LR=0` hides L and R, `SF_TOUCH_SCALE` scales button size (`0.6` to `1.5`), `SF_TOUCH_ALPHA` sets opacity (`0.15` to `1.0`), and `SF_TOUCH_HAPTICS=1` vibrates on button presses.

The game is compiled for arm64 (no emulation). If it ever stops, the next start shows why, and **Copy log** puts the log on the clipboard.

## Getting the data

The game data comes from your own copy of the Xbox disc. `sf33rdsxb` imports it, either on first launch or with:

```
sf33rdsxb --extract SOURCE --data DIR
```

`SOURCE` is one of:

- an Xbox XDVDFS disc image;
- a zip or 7z archive of that disc (the image itself, or the extracted Xbox tree);
- the extracted Xbox folder (`sf33rd.xbe` and `XB_HostPC/SF33RDXB.AFS`).

Anything else is refused, including a PlayStation 2 disc packed in a zip or 7z. The reader looks for the Xbox volume id `MICROSOFT*XBOX*MEDIA` and for `XB_HostPC/SF33RDXB.AFS`. It copies the 3rd Strike archive, the opening AIX, the fonts and the NV2A shaders, and reads the 21 sound banks (the sound effects' cue tables) out of `sf33rd.xbe`. It does not keep the XBE or copy the SF2 movies.

Data imported before the sound banks were can get them on their own:

```
sf33rdsxb --sound-banks /path/to/sf33rd.xbe --data DIR
```

Never commit anything under `data/`. It is the game itself.

## Running

```
sf33rdsxb            (Linux)
sf33rdsxb.exe        (Windows)
```

The first time, the window asks for your Xbox disc:

![The first start: where to get the game data](docs/images/import.png)

- click the window (or press Enter) and pick the disc image, or a zip or 7z of it;
- or press F and pick the extracted disc folder (the one holding `sf33rd.xbe` and `XB_HostPC`);
- or drop any of those on the window.

It imports the game into `data/` next to the program (about 1.3 GB) and starts it. The next time, it starts straight away. Only the Xbox disc works; a PlayStation 2 image is refused with a message saying so. Data imported before the sound effects were read from `sf33rd.xbe` is asked for again.

## Screenshots

| | |
|---|---|
| ![The mode menu](docs/images/mode-menu.png) | ![A fight](docs/images/fight.png) |
| ![Ken's super art](docs/images/super.png) | ![K.O.](docs/images/ko.png) |

## Controls

Players join the way they did on the Xbox: press Start on any pad.

| Xbox     | Keyboard  |
|----------|-----------|
| d-pad    | arrows    |
| A, B     | Z, X      |
| X, Y     | A, S      |
| White    | Q         |
| Black    | E         |
| L, R     | W, R      |
| Start    | Enter     |
| Back     | Backspace |

Those are the keyboard's defaults. In OPTION → BUTTON CONFIG, F1 opens the keyboard page: pick a button with the arrows, press Enter, then the new key (a key already in use swaps over). Esc goes back. The page always uses the arrows, Enter and Esc, whatever the bindings.

The keyboard is port 0. Gamepads take ports 1 to 3 in the order SDL3 reports them, and they are read even when the window is not focused.

## Display

OPTION → SCREEN ADJUST's FILTER row cycles four pictures. Left steps back and right steps on:

- OFF: each game pixel stays a hard edge.
- SMOOTH: the picture is filtered as it is scaled into the window.
- CRT CURVED: scanlines on the 448 game lines, a faint shadow mask, a light curve and a little glow.
- CRT FLAT: that same CRT, with the corners left square.

Three rows follow FILTER:

- WINDOW MODE: WINDOWED, BORDERLESS (the desktop's size) or FULLSCREEN (a mode of the display).
- RESOLUTION: the window's size, or the fullscreen mode. The list is the display's modes and the 4:3 sizes that fit it. Borderless always uses the desktop.
- ASPECT RATIO: 4:3 (the original, with bars at the sides), 16:9 (widened), or FULL (the whole window).

DEFAULT SETTING puts them back to SMOOTH in a 1280×960 window at 4:3. FILTER and the picture size are written to the system database when they change. WINDOW MODE, RESOLUTION and ASPECT RATIO are written to the host database when those rows change.

## Network

NETWORK in the mode menu plays a versus game with another machine:

- HOST MATCH waits for a player and shows this machine's address on its network. It also announces that game on the local network. When `SERVER` is set, HOST MATCH registers an open room on that relay server and shows a 4-character `ROOM CODE`.
- LOBBY lists games heard on LAN (`LAN  ...`) and open rooms on your configured `SERVER` (`NET  XXXX`). A joins the selected row; on a touch screen, a tap joins it.
- JOIN MATCH calls what you entered in `ADDR / CODE`. If `SERVER` is set and `ADDR / CODE` holds a 4-character room code, it connects through that relay server (trying direct UDP hole punching first and falling back to UDP relay over carrier NAT). Otherwise it calls a direct IPv4 address, hostname, bare IPv6 address (`::1`), or bracketed IPv6 address with port (`[2001:db8::1]:33133`).
- SERVER sets the optional `sf33-relay` host (for example `myroom.duckdns.org` or `203.0.113.10:33135`, saved across restarts). It defaults to `sf33rdsxb.duckdns.org`, the project's community relay; clear the field for LAN or direct IP play only. See [server/README.md](server/README.md) to run your own `sf33-relay` on a Raspberry Pi 3B or Linux host.
- HOST MATCH binds a dual-stack IPv6 UDP socket (`IPV6_V6ONLY=0`, falling back to IPv4 if IPv6 is unavailable) so both IPv4 and IPv6 peers can join. Direct internet hosting without `SERVER` needs UDP port `33133` forwarded on your router.
- INPUT DELAY (0 to 6 frames, 2 by default) is how late each player's pad is used. The host's is used for both. Higher leaves more time for the other machine's pad to arrive, so there are fewer rollbacks on a slow line.

Both machines need this version and the same disc imported. A disc imported before 1.2 needs importing again, because netplay uses the retail image the import now writes. The game starts both machines from the same state with the host's GAME OPTION settings; each machine keeps its own screen, sound and keys. It goes straight to the versus character select. The game ends when it goes back to the mode menu, or when a player holds BACK for two seconds, and each machine returns to its title.

The game runs ahead on a guess at the other player's pad, and when the real pad differs it goes back and runs those frames again unseen (rollback). Every half second the two machines compare a checksum of the game, and stop with a message if they ever differ.

## Layout

```
data/afs/SF33RDXB.AFS     the disc archive, read in place
data/afs/index            its members: index name bytes
data/afs/files/           the members, unpacked under their stored names
data/audio/ST3_3_OP.aix   the opening theme
data/audio/sdbk/          the sound effects' cue tables, 00.sdbk to 20.sdbk
data/fonts/
data/save/game.sqlite     the system row (includes FILTER), the directions, and ten replay slots
data/last_session.input   the last session's inputs, for replaying a bug
data/crash.log            the backtrace of the last crash
config/host.sqlite        the window and the keyboard
```

A new install creates those databases from the original defaults: the game's factory system and directions, a 1280×960 4:3 window, and the keyboard defaults above. An older ini or memory-card save is not read. SQLite is compiled into the program.

## Build

```
cmake -S . -B build -DSF_DECOMP_DIR=/path/to/3s-decomp-ogxb
cmake --build build
ctest --test-dir build --output-on-failure
```

Requirements:

- SDL3, Vulkan, OpenAL, OpenGL, zlib and libarchive;
- `glslc`, to compile the shaders;
- Python 3, for the build's code generators.

For Windows, cross-built with MinGW-w64 from Linux:

```
cmake -S . -B build-win -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64.cmake \
    -DSF_WIN_SYSROOT=/path/to/mingw64 -DSF_DECOMP_DIR=/path/to/3s-decomp-ogxb
cmake --build build-win
```

`SF_WIN_SYSROOT` is a MinGW-w64 root with SDL3, OpenAL, libarchive, zlib and the Vulkan loader (the MSYS2 `mingw-w64-x86_64-*` packages, unpacked). The DLLs the exe needs go next to it.

The Linux release package is built by [.github/workflows/linux.yml](.github/workflows/linux.yml) on Ubuntu 24.04. Every push and pull request runs [.github/workflows/ci.yml](.github/workflows/ci.yml) (Linux build and tests, Clang ASan/UBSan tests, MinGW-w64 Windows cross-compile check, and libFuzzer smoke runs).

Optional CMake flags for testing and instrumentation:

- `-DSF_TESTS_ONLY=ON`: builds `sf_import`, portable unit tests, and fuzzers without SDL3, OpenAL, Vulkan, OpenGL, `glslc`, or `3s-decomp-ogxb`.
- `-DSF_SANITIZERS=ON`: enables AddressSanitizer and UndefinedBehaviorSanitizer (`-fsanitize=address,undefined -fno-omit-frame-pointer`) on `sf_import`, the runtime libraries, and C test targets while leaving `sf_decomp` uninstrumented.
- `-DSF_BUILD_FUZZERS=ON`: builds `fuzz_xdvdfs`, `fuzz_afs`, `fuzz_xbe`, `fuzz_net_wire`, and `fuzz_relay_wire` under `tests/fuzz/` with `-fsanitize=fuzzer,address,undefined`.

For Android (arm64), with the Android SDK and NDK r30:

```
ANDROID_HOME=/path/to/sdk SF_DECOMP_DIR=/path/to/3s-decomp-ogxb android/build.sh [debug|release]
```

It builds SDL3, OpenAL Soft, liblzma and libarchive for arm64 the first time (`android/build-deps.sh`), the game as `libmain.so` with the same CMake build, and the APK with Gradle. `SF_ANDROID_SIGNING` names a release key's properties file (kept out of the repository); without it a release is signed with the debug key. Vulkan only for now; OpenGL ES is to come.

`SF_DECOMP_DIR` is a checkout of 3s-decomp-ogxb (default `../3s-decomp-ogxb`). Until it is merged, that checkout must be on its `xbox-port-data` branch. The port is 64-bit only, an ordinary position-independent program with ASLR (see [docs/porting.md](docs/porting.md#x86-64)).

`SF_SCALE=N` fixes the render scale, and `SF_COUNTRY=1..4` picks the region. The debugging switches (headless runs, input replay, frame captures) are listed in [docs/porting.md](docs/porting.md#debugging).

## Thanks

The game's C comes from the PlayStation 2 decompilation [3s-decomp](https://github.com/crowded-street/3s-decomp). That project is [Artem Pstygo](https://github.com/apstygo)'s, with [foolycooly95](https://github.com/foolycooly95), [Xkower8181](https://github.com/Xkower8181), [Lajuan Station](https://github.com/WuGambinos), [Mark Street](https://github.com/mkst), [Ziemas](https://github.com/Ziemas), and the other contributors there. The Xbox decompilation matches their C to the Xbox disc.

The port runs on [SDL](https://github.com/libsdl-org/SDL) for the window, input and timing, [OpenAL Soft](https://github.com/kcat/openal-soft) for sound, [libarchive](https://github.com/libarchive/libarchive) and [XZ Utils](https://github.com/tukaani-project/xz) to read a disc packed in a zip or 7z, [zlib](https://github.com/madler/zlib) for the disc's compressed data, and [SQLite](https://sqlite.org/) for the saves.
