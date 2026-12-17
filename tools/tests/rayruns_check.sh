#!/bin/bash
# tools/tests/rayruns_check.sh [level...]: rayruns_test.c on the campaign levels, every object created (physhost list).
# BREAK=1 the axes' margin dropped and the tolerance 0.2 (a control: must differ); BREAK=2 the changed runs' summaries not made again;
# BREAK=3 the axes not looked at (the bounds alone); 4 a ray's zero coordinates taken wrong; 5 the cut 1 % short
R=$(cd "$(dirname "$0")/../.." && pwd); T=$(mktemp -d); cp -r "$R/port/src" "$T/src"; D="$R/GoldenEye Rogue Agent/DATA/1"
case "${BREAK:-0}" in
 1) sed -i 's/define RAYRUN_TOL 2e-4f/define RAYRUN_TOL 0.2f/; s/(1.25f \* RAYRUN_TOL)/0.0f/' "$T/src/phys/player.c";;
 2) sed -i 's/        if (w->rrun) ray_run_make(w, r);//' "$T/src/phys/player.c";;
 4) sed -i 's/c->dz = (c->d\[0\] != 0.0f)/c->dz = 0/' "$T/src/phys/player.c";;
 5) sed -i 's/float e = a\[k\] + cut \* c->d\[k\];/float e = a[k] + cut * 0.99f * c->d[k];/' "$T/src/phys/player.c";;
 3) sed -i 's/if (!(nd > 0.0f \&\& nd \* nd \* r->s2 > lim)) return 0;/(void)nd; (void)lim;/' "$T/src/phys/player.c";;
esac
[ "${BREAK:-0}" = 0 ] || cmp -s "$T/src/phys/player.c" "$R/port/src/phys/player.c" && [ "${BREAK:-0}" != 0 ] && { echo "control not applied"; exit 2; }
S=$T/src; gcc -std=gnu11 -O2 -g -pthread -no-pie -w -ffp-contract=off $RR_CFLAGS -Wl,--wrap=eagl_objects_update -I$S -o $T/rr "$R/tools/physhost.c" "$R/tools/tests/rayruns_test.c" $(grep -o '\$S/[a-z_0-9/]*\.c' "$R/tools/physhost-build.sh" | grep -v player.c | sed "s#\$S#$S#") -lm || { echo "BUILD FAILED"; exit 2; }
for l in ${@:-$(ls "$D")}; do echo "$l: $(RR_LEVEL="$D/$l" PH_ALIVE=1 $T/rr "$D/$l" list 2>&1 | grep -A${A:-0} -B${V:-0} '^RAYRUNS' || echo NO RESULT)"; done; rm -rf "$T"
