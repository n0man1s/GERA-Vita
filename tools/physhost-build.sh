#!/bin/bash
# build the physics host test (tools/physhost.c)
G=$(cd "$(dirname "$0")/.." && pwd); S=$G/port/src; mkdir -p $G/build
gcc -std=gnu11 -O2 -pthread -no-pie -Wno-format-truncation -ffp-contract=off -I$S -o ${PH_OUT:-$G/build/physhost} $PH_CFLAGS $G/tools/physhost.c $S/phys/eagl_hk.c $S/phys/eagl_gsk.c $S/phys/player.c \
  $S/phys/eagl_mopp.c $S/phys/eagl_proxy.c $S/phys/eagl_cdb.c $S/world/eagl_script.c $S/char/eagl_easyaim.c $S/world/eagl_stream.c $S/ai/eagl_gear.c $S/world/eagl_obj.c $S/world/eagl_mvd.c $S/core/eagl_bpd.c $S/anim/eagl_anim.c $S/phys/eagl_ragdoll.c \
  $S/render/eagl_cpt.c $S/render/eagl_model.c $S/render/eagl_elf.c $S/particle/eagl_part.c $S/particle/eagl_mpart.c $S/render/eagl_irr.c $S/ui/eagl_hud.c $S/ui/eagl_text.c $S/render/eagl_shpx.c $S/ai/eagl_squad.c \
  $S/ai/eagl_path.c $S/ai/eagl_percept.c $S/ai/eagl_nav.c $S/char/eagl_thrown.c $S/char/eagl_cshake.c $S/game/eagl_ckpt.c $S/game/eagl_profile.c $S/game/eagl_stats.c $S/core/viv.c -lm
