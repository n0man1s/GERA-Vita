#!/bin/bash
# fkmat_check.sh: eagl_anim.c's mat_mul (extracted as it is in the source) against the old loop (tools/tests/fkmat_test.c)
set -e
G=$(cd "$(dirname "$0")/../.." && pwd); T=${TMPDIR:-/tmp}/fkmat; mkdir -p "$T"
awk '/^static void mat_mul\(const float \*A/,/^}/' "$G/port/src/anim/eagl_anim.c" > "$T/mm.h"
[ -s "$T/mm.h" ] || { echo "mat_mul not found"; exit 2; }
gcc -O2 -ffp-contract=off -DFKMAT_EXTRACT="\"$T/mm.h\"" -o "$T/fkmat_test" "$G/tools/tests/fkmat_test.c" -lm
"$T/fkmat_test"
