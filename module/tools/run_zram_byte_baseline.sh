#!/usr/bin/env bash
# Actual zram byte baseline for the captured page population.
# Writes the same non-exact pages used by the userspace store to zram1 and
# records mm_stat for LZ4 and Zstd.  No swap, no writeback, no Paper B policy.
set -eu
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
ADB=${ADB:-/home/ngerr/bin/adb}
SERIAL=${SERIAL:-0.0.0.0:6520}
ADB="$ADB -s $SERIAL"
RAW=$ROOT/build/gate/zram_population_r1.bin
OUT=$ROOT/module/workloads/data/summary/prototype/zram_bytes.txt
DEV=/data/local/tmp/zram_population_r1.bin
[ -f "$RAW" ] || { echo "missing $RAW"; exit 1; }
$ADB push "$RAW" "$DEV" >/dev/null
: > "$OUT"
for alg in lz4 zstd; do
  $ADB shell "set -e
    echo 1 > /sys/block/zram1/reset
    echo $alg > /sys/block/zram1/comp_algorithm
    echo 268435456 > /sys/block/zram1/disksize
    dd if=$DEV of=/dev/block/zram1 bs=4096 conv=fsync 2>/dev/null
    echo ALG=$alg
    cat /sys/block/zram1/mm_stat" | tr -d '\r' | tee -a "$OUT"
done
$ADB shell "echo 1 > /sys/block/zram1/reset" >/dev/null 2>&1 || true
$ADB shell "rm -f $DEV" >/dev/null 2>&1 || true
echo "wrote $OUT"
