#!/usr/bin/env bash
set -u
ADB=${ADB:-adb}
ROOT=$(cd "$(dirname "$0")/../../.." && pwd)
S=${SERIAL:-0.0.0.0:6520}
OUT=/data/local/tmp/lkm_div5.csv
KO=/data/local/tmp/z_delta.ko
BIN=/data/local/tmp/zdtest
REPS=${REPS:-5}
$ADB -s $S push "$ROOT/module/lkm/z_delta.ko" "$KO" >/dev/null
$ADB -s $S push "$ROOT/build/zdtest" "$BIN" >/dev/null
$ADB -s $S shell "echo 'rep,div,orig,compr,mem,delta,normal,exact,put_ns,get_ns,mismatch,rc' > $OUT"
for rep in $(seq 1 "$REPS"); do
  for div in 1 64 512 2048 4096; do
    $ADB -s $S shell 'swapoff /dev/zdelta0 2>/dev/null; rmmod z_delta 2>/dev/null; sleep 0.5'
    $ADB -s $S shell "insmod $KO >/dev/null; dev=\$(cat /sys/block/zdelta0/dev); major=\${dev%:*}; rm -f /dev/zdelta0; mknod /dev/zdelta0 b \$major 0; chmod 600 /dev/zdelta0; mkswap /dev/zdelta0 >/dev/null 2>&1; swapon -p 100 /dev/zdelta0"
    $ADB -s $S shell "nohup $BIN hold 8 16 50 1 register 10 lkm $div >/data/local/tmp/zd.out 2>&1 &"
    for i in $(seq 1 60); do $ADB -s $S shell 'grep -q ALL_STORED /data/local/tmp/zd.out' 2>/dev/null && break; sleep 1; done
    hold=$($ADB -s $S shell 'cat /sys/kernel/zdelta/stat' | tr -d '\r')
    for i in $(seq 1 60); do $ADB -s $S shell 'grep -q "^TOTAL" /data/local/tmp/zd.out' 2>/dev/null && break; sleep 1; done
    post=$($ADB -s $S shell 'cat /sys/kernel/zdelta/stat' | tr -d '\r')
    out=$($ADB -s $S shell 'cat /data/local/tmp/zd.out' | tr -d '\r')
    getv() { awk -v k="$1" '$1==k {print $2}' <<<"$2"; }
    orig=$(getv orig_data_bytes "$hold"); compr=$(getv compr_data_bytes "$hold"); mem=$(getv mem_used_bytes "$hold"); delta=$(getv delta_pages "$hold"); normal=$(getv normal_pages "$hold"); exact=$(getv exact_pages "$hold"); putns=$(getv put_ns_total "$hold"); getns=$(getv get_ns_total "$post"); mism=$(getv verify_mismatch_count "$post")
    rc=$(awk '/^TOTAL / {for(i=1;i<=NF;i++) if($i=="rc") print $(i+1)}' <<<"$out")
    $ADB -s $S shell "echo '$rep,$div,$orig,$compr,$mem,$delta,$normal,$exact,$putns,$getns,$mism,${rc:-1}' >> $OUT"
    $ADB -s $S shell 'swapoff /dev/zdelta0 2>/dev/null'
  done
done
$ADB -s $S shell "cat $OUT"
