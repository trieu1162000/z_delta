#!/usr/bin/env bash
set -u
ADB=${ADB:-adb}
ROOT=$(cd "$(dirname "$0")/../../.." && pwd)
S=0.0.0.0:6520
OUT=/data/local/tmp/lkm_matrix.csv
KO=/data/local/tmp/z_delta.ko
BIN=/data/local/tmp/zdtest
rep=6
for n in 4 8 16; do
  $ADB -s $S shell 'swapoff /dev/zdelta0 2>/dev/null; rmmod z_delta 2>/dev/null; sleep 0.5'
  $ADB -s $S shell "insmod $KO >/dev/null; dev=\$(cat /sys/block/zdelta0/dev); major=\${dev%:*}; rm -f /dev/zdelta0; mknod /dev/zdelta0 b \$major 0; chmod 600 /dev/zdelta0; mkswap /dev/zdelta0 >/dev/null 2>&1; swapon -p 100 /dev/zdelta0"
  $ADB -s $S shell "nohup $BIN hold $n 16 50 1 register 10 lkm >/data/local/tmp/zd.out 2>&1 &"
  for i in $(seq 1 60); do $ADB -s $S shell 'grep -q ALL_STORED /data/local/tmp/zd.out' 2>/dev/null && break; sleep 1; done
  hold=$($ADB -s $S shell 'cat /sys/kernel/zdelta/stat' | tr -d '\r')
  for i in $(seq 1 60); do $ADB -s $S shell 'grep -q "^TOTAL" /data/local/tmp/zd.out' 2>/dev/null && break; sleep 1; done
  post=$($ADB -s $S shell 'cat /sys/kernel/zdelta/stat' | tr -d '\r')
  out=$($ADB -s $S shell 'cat /data/local/tmp/zd.out' | tr -d '\r')
  getv() { awk -v k="$1" '$1==k {print $2}' <<<"$2"; }
  orig=$(getv orig_data_bytes "$hold"); compr=$(getv compr_data_bytes "$hold"); mem=$(getv mem_used_bytes "$hold"); cache=$(getv tmpl_cache_bytes "$hold"); tmpl=$(getv tmpl_count "$hold"); delta=$(getv delta_pages "$hold"); normal=$(getv normal_pages "$hold"); exact=$(getv exact_pages "$hold"); putns=$(getv put_ns_total "$hold"); getns=$(getv get_ns_total "$post"); mism=$(getv verify_mismatch_count "$post")
  sweep=$(awk '/^CHILD / {for(i=1;i<=NF;i++) if($i=="sweep_us") s+=$(i+1)} END{print s+0}' <<<"$out")
  restore=$(awk '/^CHILD / {for(i=1;i<=NF;i++) if($i=="restore_us") s+=$(i+1)} END{print s+0}' <<<"$out")
  rc=$(awk '/^TOTAL / {for(i=1;i<=NF;i++) if($i=="rc") print $(i+1)}' <<<"$out")
  $ADB -s $S shell "echo 'z_delta_lkm,$rep,$n,$orig,$compr,$mem,$cache,$tmpl,$delta,$normal,$exact,$putns,$getns,$mism,$sweep,$restore,${rc:-1}' >> $OUT"
  $ADB -s $S shell 'swapoff /dev/zdelta0 2>/dev/null'
done
$ADB -s $S shell "tail -4 $OUT"
