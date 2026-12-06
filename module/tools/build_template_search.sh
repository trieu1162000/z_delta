#!/usr/bin/env bash
set -eu
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
mkdir -p "$ROOT/build"
cc -O2 -Wall -Wextra -o "$ROOT/build/template_search_bench" \
  "$ROOT/module/prototype/template_search_bench.c" -lzstd
ls -l "$ROOT/build/template_search_bench"
