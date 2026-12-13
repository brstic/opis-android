#!/bin/sh
# Build the bench CLI (macOS/Linux) that runs the OPIS core against a real OpenPort 2.0 over serial.
set -e
DIR="$(cd "$(dirname "$0")/../.." && pwd)"
CC="${CC:-cc}"; CXX="${CXX:-c++}"
TMP="$(mktemp -d)"
$CC  -std=c11   -O2 -DOP2_ANDROID_USB -I"$DIR/app/src/main/cpp" -c "$DIR/app/src/main/cpp/op2lib/op2.c" -o "$TMP/op2.o"
$CXX -std=c++17 -O2 -DOP2_ANDROID_USB -I"$DIR/app/src/main/cpp" -I"$DIR/app/src/main/cpp/engine" "$DIR/tools/op2-cli/op2_cli.cpp" "$TMP/op2.o" -o "$DIR/op2-cli"
echo "built $DIR/op2-cli"
