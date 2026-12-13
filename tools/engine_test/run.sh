#!/bin/sh
# Build and run the OPIS engine tests on this computer (demo car + demo pack, ELM327 emulator, record / replay):
#   tools/engine_test/run.sh   ->  "ALL ENGINE TESTS PASSED"
set -e
here=$(cd "$(dirname "$0")" && pwd); root="$here/../.."
c++ -std=c++17 -O1 -Wall -Wno-unused-function -I"$root/app/src/main/cpp/engine" -I"$root/app/src/main/cpp" -I"$root/tools/elm-sim" \
    "$here/test_engine.cpp" -o "$here/test_engine"
c++ -std=c++17 -O1 -Wall -Wno-unused-function -I"$root/app/src/main/cpp/engine" -I"$root/app/src/main/cpp" \
    "$here/test_doip.cpp" -o "$here/test_doip"
"$here/test_doip" "$root/app/src/main/assets/demo/DEMO.json" "${TMPDIR:-/tmp}"
exec "$here/test_engine" "$root/app/src/main/assets/demo/DEMO.json" "${TMPDIR:-/tmp}"
