#!/bin/bash
# Level-cycle host run: tools/levelhost/run.sh <out.txt> [gera args] (env: HOST_FRAMES, HOST_FE_NEXT, HOST_VERBOSE, HOST_STRICT)
H=$(cd "$(dirname "$0")" && pwd); O=${HOST_OUT:-/tmp/levelhost}; R=$1; shift
export ASAN_OPTIONS=${ASAN_OPTIONS:-detect_leaks=0} HOST_GLOBALS=$O/host_globals.txt HOST_KEEP=${HOST_KEEP:-$H/keep.txt}
cd $O && timeout ${HOST_TIMEOUT:-1500} ./gera_host "$@" > $R.raw 2>&1; rc=$?
python3 $H/sym.py $O/gera_host < $R.raw > $R; echo "rc=$rc"
