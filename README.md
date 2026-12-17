# GERA — GoldenEye: Rogue Agent for the PlayStation Vita

An unofficial port of GoldenEye: Rogue Agent to the PS Vita, built from the **Xbox (NTSC-U)** release.

GERA is a fan project. It is not affiliated with, endorsed by or connected to Electronic Arts, Amazon, MGM, EON, Danjaq, or Sony.
GoldenEye and James Bond are trademarks of their respective owners.

<img src="screenshots/2026-12-16-150045.png" alt="Screen1" width="600">

## What this repository contains
- **Only original code**: the Vita runtime (`port/`), tools (`tools/`).
- **No game data, executables or disassembly.** You need your own copy of the game (see below).
  
### Features
- Optimized for stock CPU speed (333mhz) and runs at a stable 30 FPS. Achieved via extensive ARM NEON optimizations and multithreading.
- Native 16x9 aspect ratio and resolution (960x544), with 2x MSAA
- Improved aim curve & adjustable thumbstick dead zones
- UI/UX improvements: autosave support replaces manual prompts, and players can now adjust audio/video options while in-game.
- Experimental debug menu with additional tweaks and cheats.
- Experimental 60 FPS mode

## Playing

### Requirements
- firmware-modded PS Vita with HENkaku/Enso
- About 2.5 GB free space for the game data (not including multiplayer maps. See tips/tricks below)
- `libshacccg.suprx` / SharkF00D plugin
- Your own **Xbox (NTSC-U)** disc of GoldenEye: Rogue Agent, dumped on your own hardware.
- (Recommended) set GPU and XBAR overclock to 222mhz for best performance. CPU beyond 333mhz is not necessary, but can help a little. The game does not benefit from the use of capunlocker.

### Installing
1. Install GERA.vpk with VitaShell
2. Copy the whole `DATA` folder from your disc dump to `ux0:data/GERA`. Create the `GERA` folder if it does not exist. The .xbe files and eaglrm.o are not needed.
3. Start the game. The first start compiles and caches the shaders, it takes about 1-2 minutes in total.

### Tips/tricks
- GERA writes its own files next to the data: saves in `ux0:data/GERA/SAVE/`, the Vita Options settings in `ux0:data/GERA/vita.cfg`, and the shader cache in `ux0:data/GERA/shadercache.bin`.
- The game runs at **30 fps**, like the original: its logic is tied to the frame time. Profile Options -> Vita Options has an experimental 60 FPS Mode and Dynamic Resolution, both off by default.
- Enable Debug Menu: Add the line `gera_debug=1` at the bottom of vita.cfg, and save.
- Not all of the content in Rogue Agent's 'DATA' directory is necessary. Inside it, there are two folders labeled `1` and `2`. 1 is for campaign, 2 is multiplayer. 2 can be safely removed in order to save space, as its files are not loaded.

## Building the codebase

### Dependencies
- Linux or WSL with `bash`, `git`, `cmake` (3.16 or newer), `make`, `curl`, `tar` and `patch`.
- A native C compiler with C11 support and the C library headers (on Debian / Ubuntu: `build-essential`). FFmpeg's `configure` checks the host compiler before it cross-compiles.
- [VitaSDK](https://vitasdk.org/), with `VITASDK` set and `$VITASDK/bin` on the `PATH`. GERA also links the SDK packages
  `vitashark`, `SceShaccCgExt`, `math-neon` and `taihen`, and vitaGL builds against the SDK's own `vitaGL` headers: the standard VitaSDK install has them all; on a minimal SDK, add them with `vdpm`.
- Internet access for the first two steps (they fetch vitaGL and FFmpeg from GitHub).
- Optional: `python3` for the inspection tools in `tools/`; `gcc-multilib` for the 32-bit host harness in `tools/levelhost/`.

### Steps
```bash
export VITASDK=/usr/local/vitasdk; export PATH=$VITASDK/bin:$PATH   # wherever your VitaSDK is
tools/build_vitagl.sh      # once: vitaGL at the SDK's commit + GERA's three patches -> $VITASDK/arm-vita-eabi/lib/libvitaGL_gera.a
tools/build_ffmpeg.sh      # once: FFmpeg's VP6 decoder only (libavcodec / libavutil) for the movies -> $VITASDK/arm-vita-eabi/lib
cmake -S port -B build && cmake --build build   # -> build/GERA.vpk
```
`tools/build_vitagl.sh` clones vitaGL from GitHub and applies `tools/vitagl-nodownscale.patch`,
`tools/vitagl-shadercache.patch` and `tools/vitagl-drs.patch`. `-DGERA_VGL_GERA=OFF` links the SDK's stock vitaGL instead,
without the shader cache and dynamic resolution.

### Developer builds
All are CMake options, off by default. They write their logs to `ux0:data/GERA/`.

| Option | What it adds |
|---|---|
| `GERA_LOG` | `gera.log`: the game's log, through a ring buffer and a writer thread, plus a watchdog |
| `GERA_LOG_EYE`, `GERA_LOG_LADDER`, `GERA_LOG_VEH`, `GERA_LOG_NPC` | `GERA_LOG` with only one subsystem's lines |
| `GERA_PROF` | `prof.log`: CPU time per frame by section, every 60 frames |
| `GERA_GPUPROF` | `GERA_PROF` plus the GPU's time per scene and the draws by section (`GERA_PASS_PROBE`: GPU time with each pass left out) |
| `GERA_DRAWPROF` | `GERA_PROF` plus the CPU cost of the level mesh draws |
| `GERA_STALL_LOG` | `stall.log`: frames that took 150 ms or more, and freezes, at release timing |
| `GERA_LEVEL` | The level the app starts in (default `1/1_99`, the front end) |

`port/CMakeLists.txt` documents the rest. In every build, a `gera_debug=1` line in `ux0:data/GERA/vita.cfg` adds a
Debug Menu to Profile Options (level select, checkpoint jumps, god mode, free fly, a memory overlay and more).

## Repository layout
| Path | Purpose |
|---|---|
| `port/` | The Vita application (CMake + VitaSDK) |
| `port/src/` | Its sources, a folder per system: `game` (the main loop, profile, stats, checkpoints), `core` (file readers, shared helpers, frame pacing, profiling), `render`, `particle`, `phys`, `ai`, `anim`, `char` (characters, the player's weapons and powers), `world` (placed objects, level script, streaming), `audio`, `movie`, `ui`. Includes name the folder: `#include "audio/snd.h"` |
| `port/third_party/` | minimp3 and stb_truetype (see `THIRD_PARTY.md`) |
| `tools/` | Patches and build scripts for vitaGL / FFmpeg, host test harnesses (`tools/tests/`, `tools/levelhost/`), and Python tools for inspecting your own game files |

## AI Usage
Assisted via Claude. Extensively tested on a PCH 1101 Vita console.

## License
GERA's own code is licensed under the GNU Lesser General Public License, version 2.1 or any later version: see `LICENSE.md`. `THIRD_PARTY.md` lists the libraries GERA builds with and their licenses.
