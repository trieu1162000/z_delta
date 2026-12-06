#!/usr/bin/env bash
# Run the userspace delta-store prototype on the measurement dumps, one rep at a time.
set -eu
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
RAW="$ROOT/module/workloads/data/dumps/gate"
OUT="$ROOT/module/workloads/data/summary/prototype"
BIN="$ROOT/build/zdelta_store"
mkdir -p "$OUT"
APPS=(settings messaging documentsui calendar gallery3d deskclock dialer quicksearchbox)
for rep in 1 2 3; do
  args=()
  for a in "${APPS[@]}"; do
    args+=(--app="$RAW/${a}_r${rep}.bin")
  done
  "$BIN" --base="$RAW/zygote_gate.bin" "${args[@]}" > "$OUT/zdelta_r${rep}.txt"
  tail -12 "$OUT/zdelta_r${rep}.txt"
done
