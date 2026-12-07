#!/usr/bin/env bash
# Build the page_snapshot profiler for Android x86_64.
set -eu
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
NDK=${NDK:-$HOME/opt/android-ndk-r27c}
[ -d "$NDK" ] || NDK=${ANDROID_NDK:-$HOME/android-ndk-r27c}
CC="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/x86_64-linux-android29-clang"
mkdir -p "$ROOT/build"
$CC -O2 -Wall -Wextra -o "$ROOT/build/page_snapshot" \
  "$ROOT/module/tools/page_snapshot.c" -ldl
file "$ROOT/build/page_snapshot"
ls -l "$ROOT/build/page_snapshot"
