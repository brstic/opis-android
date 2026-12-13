#!/bin/sh
# Build the OPIS engine test suite with the Android NDK and run it on a connected device/emulator.
# It exercises the engine against the simulator: scan, fault + freeze-frame decode, coding writes
# (0x27 unlock + 0x2E, wrong-key rejection), K-line KWP2000 SecurityAccess, guided jobs, VW TP 2.0, live data.
# The same tests as tools/engine_test/run.sh, built for the phone; no car or adapter needed.
#
# Usage: tools/run-engine-tests.sh [data pack]   (default: the demo pack the app ships)  -> "ALL ENGINE TESTS PASSED"
set -e
DIR="$(cd "$(dirname "$0")/.." && pwd)"
PACK="${1:-$DIR/app/src/main/assets/demo/DEMO.json}"
: "${ANDROID_NDK:=$(ls -d "${ANDROID_HOME:-$HOME/Library/Android/sdk}"/ndk/* 2>/dev/null | tail -1)}"
HOST=$(ls "$ANDROID_NDK/toolchains/llvm/prebuilt/" | head -1)
ABI=$(adb shell getprop ro.product.cpu.abi | tr -d '\r')
case "$ABI" in
  arm64-v8a)  TRIPLE=aarch64-linux-android ;;
  x86_64)     TRIPLE=x86_64-linux-android ;;
  armeabi-v7a)TRIPLE=armv7a-linux-androideabi ;;
  *) echo "unsupported ABI $ABI"; exit 1 ;;
esac
CXX="$ANDROID_NDK/toolchains/llvm/prebuilt/$HOST/bin/${TRIPLE}26-clang++"
DIR="$(cd "$(dirname "$0")/.." && pwd)"
OUT=$(mktemp -d)
"$CXX" -std=c++17 -O2 -I"$DIR/app/src/main/cpp/engine" -I"$DIR/app/src/main/cpp" -I"$DIR/tools/elm-sim" "$DIR/tools/engine_test/test_engine.cpp" -o "$OUT/test_engine"
LIBCXX="$ANDROID_NDK/toolchains/llvm/prebuilt/$HOST/sysroot/usr/lib/$TRIPLE/libc++_shared.so"
adb push "$OUT/test_engine" "$LIBCXX" /data/local/tmp/ >/dev/null
adb push "$PACK" /data/local/tmp/pack.json >/dev/null
adb shell chmod 755 /data/local/tmp/test_engine
adb shell "cd /data/local/tmp && LD_LIBRARY_PATH=/data/local/tmp ./test_engine /data/local/tmp/pack.json /data/local/tmp"
