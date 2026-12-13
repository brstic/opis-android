#!/bin/sh
# Build and start the Wi-Fi ELM327 emulator: tools/elm-sim/run.sh [port] [--stn] [--clone] [--pack pack.json [--vin VIN]]
set -e
here=$(cd "$(dirname "$0")" && pwd)
c++ -std=c++17 -O1 -I"$here/../../app/src/main/cpp" -I"$here/../../app/src/main/cpp/engine" -I"$here" "$here/elm_sim.cpp" -o "$here/elm_sim"
exec "$here/elm_sim" "$@"
