#!/bin/bash
# Tests on packs you built from your own installation (not shipped): every guided job, coding backup / restore /
# text fields / whole coding, online authorization, and the jobs again over DoIP where the pack has it, each against the simulated car made from the same pack.
#   tools/engine_test/run_pack.sh ~/opis-data/packs/VW37X.json [more packs ...]   ->  "ALL PACK TESTS PASSED"
set -o pipefail
[ -f "$1" ] || { echo "usage: $0 <pack.json> [more packs ...]"; exit 2; }
here=$(cd "$(dirname "$0")" && pwd); root="$here/../.."; out="${TMPDIR:-/tmp}/opis-pack-test"; mkdir -p "$out"
inc="-I$root/app/src/main/cpp/engine -I$root/app/src/main/cpp -I$root/tools/elm-sim"
for t in test_jobs test_backup test_sfd; do c++ -std=c++17 -O1 $inc "$here/$t.cpp" -o "$out/$t" || exit 1; done
bad=0
for p in "$@"; do
    r=""; n=$(basename "$p" .json)
    "$out/test_jobs" "$p" "$out" > "$out/$n.jobs.log" 2>&1 || r="$r jobs"
    if grep -q '"doip"' "$p"; then "$out/test_jobs" "$p" "$out" --doip > "$out/$n.doip.log" 2>&1 || r="$r doip"; fi
    "$out/test_backup" "$p" "$out" > "$out/$n.backup.log" 2>&1 || r="$r backup"
    if grep -q '"pvd"' "$p"; then "$out/test_sfd" "$p" "$out" > "$out/$n.sfd.log" 2>&1 || r="$r sfd"; fi
    if [ -z "$r" ]; then echo "ok    $n"; else echo "FAIL  $n:$r   (logs: $out/$n.*.log)"; bad=$((bad+1)); fi
done
[ $bad = 0 ] && echo "ALL PACK TESTS PASSED" || { echo "PACK TESTS FAILED: $bad of $#"; exit 1; }
