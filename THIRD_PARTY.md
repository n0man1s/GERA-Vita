# Third-party software

GERA's VPK statically links the libraries below. Their source is available upstream, and this repository's build
scripts rebuild them, so anyone can rebuild GERA against modified versions of them.

| Component | Used for | License | Where |
|---|---|---|---|
| vitaGL | OpenGL on the Vita's GPU | LGPL-3.0 | [Rinnegatamante/vitaGL](https://github.com/Rinnegatamante/vitaGL); built by `tools/build_vitagl.sh` |
| GERA's vitaGL patches | `tools/vitagl-nodownscale.patch`, `tools/vitagl-shadercache.patch`, `tools/vitagl-drs.patch` | LGPL-3.0 (changes to vitaGL) | this repository |
| vitaShaRK | Runtime shader compiler used by vitaGL | LGPL-3.0 | [Rinnegatamante/vitaShaRK](https://github.com/Rinnegatamante/vitaShaRK); part of VitaSDK |
| math-neon | NEON math routines used by vitaGL | MIT | [Rinnegatamante/math-neon](https://github.com/Rinnegatamante/math-neon); part of VitaSDK |
| FFmpeg (libavcodec, libavutil) | The VP6 decoder for the game's movies, built with no GPL parts | LGPL-2.1-or-later | [FFmpeg](https://ffmpeg.org/) n7.1.1; built by `tools/build_ffmpeg.sh` |
| GERA's FFmpeg patch | `tools/ffmpeg-vp6-gera.patch` (VP6 decoding speed) | LGPL-2.1-or-later (changes to FFmpeg) | this repository |
| minimp3 | MPEG audio frames in the EALayer3 sound streams | CC0-1.0 | `port/third_party/minimp3/` ([lieff/minimp3](https://github.com/lieff/minimp3)) |
| stb_truetype | Font rasterising (front end text, debug menu, shader-caching screen) | MIT or public domain | `port/third_party/stb/` ([nothings/stb](https://github.com/nothings/stb)) |
| VitaSDK | Toolchain, newlib, system stubs | Their own licenses | [vitasdk.org](https://vitasdk.org/) |

The full license texts are in each project's repository, and next to the copies kept here
(`port/third_party/*/LICENSE`).
