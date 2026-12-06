#!/usr/bin/env bash
set -eu
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
mkdir -p "$ROOT/build"
cc -O2 -Wall -Wextra -o "$ROOT/build/zdelta_store" \
  "$ROOT/module/prototype/zdelta_store.c" -lzstd
ls -l "$ROOT/build/zdelta_store"
