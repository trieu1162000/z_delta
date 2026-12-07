#!/usr/bin/env bash
set -u
ADB=${ADB:-adb}
ROOT=$(cd "$(dirname "$0")/../../.." && pwd)
S=0.0.0.0:6520
OUT=/data/local/tmp/zram_div.csv
BIN=/data/local/tmp/zdtest
$ADB -s $S push $ROOT/build/zdtest "$BIN" >/dev/null
$ADB -s $S shell "echo 'div,orig,compr,mem,meta' > $OUT"
for div in 1 64 512 2048 4096; do
  $ADB -s $S shell 'swapoff /dev/zdelta0 2>/dev/null; swapoff /dev/block/zram0 2>/dev/null; echo 1 > /sys/block/zram0/reset; echo 134217728 > /sys/block/zram0/disksize; echo zstd > /sys/block/zram0/comp_algorithm; mkswap /dev/block/zram0 >/dev/null 2>&1; swapon -p 100 /dev/block/zram0'
  $ADB -s $S shell "nohup $BIN hold 8 16 50 1 0 10 x $div >/data/local/tmp/zd.out 2>&1 &"
  for i in $(seq 1 60); do $ADB -s $S shell 'grep -q ALL_STORED /data/local/tmp/zd.out' 2>/dev/null && break; sleep 1; done
  mm=$($ADB -s $S shell 'cat /sys/block/zram0/mm_stat' | tr -d '\r')
  meta=$($ADB -s $S shell 'cat /sys/block/zram0/zdelta_stat' 2>/dev/null | tr -d '\r' | awk '$1=="tmpl_meta_bytes"{print $2}')
  orig=$(echo $mm | awk '{print $1}'); compr=$(echo $mm | awk '{print $2}'); mem=$(echo $mm | awk '{print $3}')
  $ADB -s $S shell "echo '$div,$orig,$compr,$mem,${meta:-0}' >> $OUT"
  $ADB -s $S shell 'swapoff /dev/block/zram0 2>/dev/null'
done
$ADB -s $S shell "cat $OUT"
