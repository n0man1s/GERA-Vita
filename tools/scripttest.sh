#!/bin/bash
# C = Python check of the level script on every level: a tools/tour.py trace per level, replayed by the host
# build (tools/scripthost.c) and by tools/script.py; prints one line per level. Usage: tools/scripttest.sh [levels...]
G=$(cd "$(dirname "$0")/.." && pwd); S=$G/port/src; O=${TOUR_OUT:-$G/build/tour}; mkdir -p $O
D="$G/GoldenEye Rogue Agent/DATA"
gcc -O1 -no-pie -Wall -Wno-unused-function -Wno-format-truncation -ffp-contract=off -I$S -o $O/scripthost $G/tools/scripthost.c $G/tools/hkstub.c $S/world/eagl_script.c $S/game/eagl_stats.c $S/char/eagl_easyaim.c $S/world/eagl_stream.c \
    $S/ai/eagl_gear.c $S/world/eagl_obj.c $S/world/eagl_mvd.c $S/core/eagl_bpd.c $S/anim/eagl_anim.c $S/render/eagl_cpt.c $S/render/eagl_model.c $S/render/eagl_elf.c $S/particle/eagl_part.c $S/particle/eagl_mpart.c $S/render/eagl_irr.c $S/ui/eagl_hud.c $S/ui/eagl_text.c $S/render/eagl_shpx.c $S/ai/eagl_squad.c $S/ai/eagl_path.c $S/ai/eagl_percept.c $S/ai/eagl_nav.c $S/char/eagl_thrown.c $S/char/eagl_cshake.c $S/game/eagl_ckpt.c $S/game/eagl_profile.c $S/core/viv.c -lm || exit 1
LV=${@:-$(cd "$D" && ls -d 1/*/ | sed 's#/$##')}
for l in $LV; do
    n=${l//\//_}; L="$D/$l"
    [ -f "$L/level.viv" ] || continue
    python3 $G/tools/tour.py "$L" > $O/$n.st
    $O/scripthost "$L" $O/$n.st | grep '^\[script' > $O/$n.c.txt
    (cd $G && python3 tools/script.py "$L" $O/$n.st) | grep '^\[script' > $O/$n.py.txt
    if cmp -s $O/$n.c.txt $O/$n.py.txt; then echo "$l: same ($(wc -l < $O/$n.c.txt) lines)"
    else echo "$l: DIFFERENT ($(wc -l < $O/$n.c.txt) / $(wc -l < $O/$n.py.txt) lines)"; diff $O/$n.py.txt $O/$n.c.txt | head -5; fi
done
