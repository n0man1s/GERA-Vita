#!/bin/bash
# Level-cycle host harness: GERA built for x86 (32-bit, as the Vita) with ASan and the shims in tools/levelhost.
# Usage: tools/levelhost/build.sh [out-dir]   (VITASDK: the SDK whose psp2 / vitaGL headers are used)
G=$(cd "$(dirname "$0")/../.." && pwd); S=$G/port/src; H=$G/tools/levelhost; O=${1:-/tmp/levelhost}
VS=${VITASDK:-$G/vitasdk}; I=$O/inc
mkdir -p $O/obj $I
for x in psp2 psp2common vitaGL.h vitashark.h vitasdk; do ln -sfn $VS/arm-vita-eabi/include/$x $I/$x; done
HD=${HOST_DATA:?set HOST_DATA to the game data root (the folder holding DATA/), ending in /}
CF="-DDATA_ROOT=\"$HD\" -m32 -g -O1 -std=gnu11 -fno-omit-frame-pointer -fsanitize=address -fno-common -DGERA_LOG -DGERA_WD -DGERA_HOST -D__builtin_arm_get_fpscr()=0u -D__builtin_arm_set_fpscr(x)=((void)(x)) $HOST_CFLAGS -Wno-int-conversion -Wno-format-truncation -Werror=implicit-function-declaration -I$I -I$S -I$G/port/third_party -I$H"
SRCS=$(grep -o "src/[a-z_0-9/]*\.c" $G/port/CMakeLists.txt | sed 's#src/##' | sort -u | grep -v "^movie/movie.c$")
pids=(); fail=0
for f in $SRCS; do
  b=$(basename ${f%.c}); o=$O/obj/$b.o
  if [ ! -f $o ] || [ $S/$f -nt $o ] || [ -n "$(find $S -name '*.h' -newer $o | head -1)" ]; then
    (gcc $CF -c $S/$f -o $o 2> $O/obj/$b.err || { cat $O/obj/$b.err; exit 1; }) & pids+=($!)
    if [ ${#pids[@]} -ge ${JOBS:-3} ]; then wait ${pids[0]} || fail=1; pids=("${pids[@]:1}"); fi
  fi
done
for p in "${pids[@]}"; do wait $p || fail=1; done
[ $fail = 0 ] || exit 1
for f in host_gl host_sce host_movie host_track; do gcc $CF -c $H/$f.c -o $O/obj/$f.o || exit 1; done
# the global objects GERA's sources define (for the statics' snapshot)
for f in $SRCS; do nm --defined-only $O/obj/$(basename ${f%.c}).o | awk -v f=$(basename $f) '$2 ~ /^[DB]$/ {print $3" "f}'; done > $O/host_globals.txt
gcc -m32 -no-pie -fsanitize=address $HOST_LDFLAGS -o $O/gera_host $O/obj/*.o \
  -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free,--wrap=strdup -lm -lpthread || exit 1
echo "built $O/gera_host"
