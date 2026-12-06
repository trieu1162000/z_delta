#!/usr/bin/env bash
set -eu
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
KDIR=${KDIR:-$ROOT/build/kernel-build}
if [ ! -e "$KDIR/Module.symvers" ]; then
  bash "$ROOT/module/tools/setup_kernel_build.sh"
fi
OUT="$ROOT/build/zdelta_store_module"
mkdir -p "$OUT"
cp "$ROOT/module/src/zdelta_store/zdelta_store.c" \
   "$ROOT/module/src/zdelta_store/Makefile" "$OUT/"
make -C "$KDIR" M="$OUT" modules
ls -l "$OUT/zdelta_store.ko"
