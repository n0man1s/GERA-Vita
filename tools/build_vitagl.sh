#!/bin/bash
# GERA: vitaGL rebuilt from the SDK's own commit with GERA's build flags, installed beside the SDK's library as
# libvitaGL_gera.a (CMake -DGERA_VGL_GERA=ON links it; the SDK's libvitaGL.a is left alone).
#   2bdbe89 = the SDK package's commit: rebuilt with NO_DEBUG=1 (the package's flag) its .text is byte-identical to the
#   installed libvitaGL.a in all 30 objects.
# The speed flags traced against GERA's use:
#   PRIMITIVES_SPEEDHACK  safe (GERA draws only GL_TRIANGLES / GL_TRIANGLE_STRIP): skips the polygon-mode restore check
#   DRAW_SPEEDHACK        NOT safe: glDrawArrays from a buffer ignores `first` (GERA draws with first != 0: the HUD, the
#                         decals, the eye overlays, ...); for client arrays it also passes the CPU pointer to the GPU
#   INDICES_DRAW_SPEEDHACK no effect (only client-memory index arrays; GERA always binds an index buffer)
#   BUFFERS_SPEEDHACK     NOT safe: glBufferSubData writes in place while the GPU may still read the old data
#   TEXTURES_SPEEDHACK    NOT safe: textures stop being marked in use, so a delete frees memory the GPU still reads
#   SAMPLERS_SPEEDHACK, MATH_SPEEDHACK, CIRCULAR_POOL_SPEEDHACK: no measurable gain / unsafe (see the doc)
# GERA's patch (tools/vitagl-nodownscale.patch): the flag vgl_skip_mip_downscale, which GERA sets around its
#   uncompressed textures' chain allocation (eagl_tex.c, CMake GERA_VGL_NODOWNSCALE) so gpu_alloc_mipmaps skips the
#   downscale whose levels GERA overwrites at once. With it, only gpu_utils.o differs from the SDK's library.
# GERA's patch (tools/vitagl-drs.patch, dynamic resolution):
#   vglGetFramebufferDepthStencil (an FBO's depth / stencil surface, made at once, for its force-load / store modes) and
#   vgl_scene_end_cb (called after each scene's sceGxmEndScene with its fence value: the GPU frame timer, drs.c)
# PRIMITIVES_SPEEDHACK is no longer built in by default (one change at a time): SPEEDHACK=1 adds it.
# Usage: VITASDK=... [SPEEDHACK=1] tools/build_vitagl.sh [extra make flags]   (needs git access to github.com)
set -euo pipefail
: "${VITASDK:?set VITASDK}"
export PATH="$VITASDK/bin:$PATH"
COMMIT=2bdbe89
W="${TMPDIR:-/tmp}/gera-vitagl"
rm -rf "$W"; git clone -q https://github.com/Rinnegatamante/vitaGL.git "$W"
P="$(cd "$(dirname "$0")" && pwd)/vitagl-nodownscale.patch"
P2="$(cd "$(dirname "$0")" && pwd)/vitagl-shadercache.patch"
P3="$(cd "$(dirname "$0")" && pwd)/vitagl-drs.patch"
cd "$W"; git checkout -q "$COMMIT"
git apply "$P"
git apply "$P2"
git apply "$P3"
# HAVE_SHADER_CACHE with GERA's pair-keyed, checked cache (vitagl-shadercache.patch);
# NO_SPLASHSCREEN: GERA draws its own first screens (bootscr.c)
FLAGS="NO_DEBUG=1 HAVE_SHADER_CACHE=1 NO_SPLASHSCREEN=1"; [ "${SPEEDHACK:-0}" = 1 ] && FLAGS="$FLAGS PRIMITIVES_SPEEDHACK=1"
make -j"$(nproc)" $FLAGS "$@" > build.log 2>&1 || { tail -20 build.log; exit 1; }
cp libvitaGL.a "$VITASDK/arm-vita-eabi/lib/libvitaGL_gera.a"
echo "installed $VITASDK/arm-vita-eabi/lib/libvitaGL_gera.a (vitaGL $COMMIT + vitagl-nodownscale.patch + vitagl-shadercache.patch + vitagl-drs.patch, $FLAGS $*)"
