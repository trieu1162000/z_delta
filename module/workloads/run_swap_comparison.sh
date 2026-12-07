#!/usr/bin/env bash
# Reproduce the controlled z_delta swap-path comparison on a rooted Android or
# Cuttlefish guest.  Run from the repository root.
#
#   ADB=adb SERIAL=127.0.0.1:6520 bash module/workloads/run_swap_comparison.sh
#
# The guest must expose /sys/block/zram0 and /sys/kernel/mm/zdelta/register_zygote.
set -u
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
ADB=${ADB:-adb}
SERIAL=${SERIAL:-127.0.0.1:6520}
OUT=${OUT:-$ROOT/results/kernel_comparison_repro.csv}
TMPL=${TMPL:-16}
COW=${COW:-50}
REPS=${REPS:-5}
NS=${NS:-"4 8 12 16"}
ARMS=${ARMS:-"zram-zstd z_delta"}
BIN=$ROOT/build/zdtest

sh_() { "$ADB" -s "$SERIAL" shell "$@" 2>&1 | tr -d '\r'; }

if [ ! -x "$BIN" ]; then
  mkdir -p "$ROOT/build"
  cc -static -O2 -o "$BIN" "$ROOT/module/workloads/zdtest.c" || exit 1
fi

"$ADB" -s "$SERIAL" wait-for-device
"$ADB" -s "$SERIAL" root >/dev/null 2>&1 || true
sleep 1
"$ADB" -s "$SERIAL" wait-for-device
"$ADB" -s "$SERIAL" push "$BIN" /data/local/tmp/zdtest >/dev/null
"$ADB" -s "$SERIAL" push "$ROOT/module/workloads/guest_run_one.sh" /data/local/tmp/run_one.sh >/dev/null
sh_ chmod 755 /data/local/tmp/zdtest /data/local/tmp/run_one.sh

mkdir -p "$(dirname "$OUT")"
: > "$OUT"
echo "arm,rep,napps,tmpl_mb,cow_pct,rounds,register,orig_bytes,compr_bytes,zram_mem_used,tmpl_pinned,tmpl_meta,exact_pages,delta_pages,normal_pages,prefilter_skips,fallbacks,delta_bytes,put_ns,get_ns,verify_mismatch,bad_pages" >> "$OUT"

getf() { awk -v k="$1" '$1==k {print $2}' <<<"$2"; }

for rep in $(seq 1 "$REPS"); do
  for N in $NS; do
    for arm in $ARMS; do
      case "$arm" in
        zram-zstd) reg="" ;;
        z_delta) reg=register ;;
        *) echo "unknown arm $arm" >&2; exit 2 ;;
      esac
      raw=$(sh_ "/data/local/tmp/run_one.sh $arm $rep $N $reg")
      mm=$(awk '/^MM / {for (i=2;i<=NF;i++) printf "%s ", $i; print ""}' <<<"$raw")
      zd=$(awk '/^ZD_HOLD$/{f=1;next}/^ZD_HOLD_END/{f=0}f' <<<"$raw")
      zd_post=$(awk '/^ZD_POST$/{f=1;next}/^ZD_POST_END/{f=0}f' <<<"$raw")
      orig=$(awk '{print $1}' <<<"$mm")
      compr=$(awk '{print $2}' <<<"$mm")
      mem=$(awk '{print $3}' <<<"$mm")
      pinned=$(getf tmpl_pinned_bytes "$zd")
      meta=$(getf tmpl_meta_bytes "$zd")
      exact=$(getf exact_tmpl_pages "$zd")
      delta=$(getf delta_pages "$zd")
      normal=$(getf normal_pages "$zd")
      skips=$(getf prefilter_skips "$zd")
      fallb=$(getf fallbacks "$zd")
      dbytes=$(getf delta_compr_bytes "$zd")
      putns=$(getf put_ns_total "$zd")
      getns=$(getf get_ns_total "$zd_post")
      mism=$(getf verify_mismatch_count "$zd_post")
      bad=$(awk '/^CHILD / {for(i=1;i<=NF;i++) if($i=="bad") b+=$(i+1)} END{print b+0}' <<<"$raw")
      echo "$arm,$rep,$N,$TMPL,$COW,1,${reg:+1},${orig:-0},${compr:-0},${mem:-0},${pinned:-0},${meta:-0},${exact:-0},${delta:-0},${normal:-0},${skips:-0},${fallb:-0},${dbytes:-0},${putns:-0},${getns:-0},${mism:-0},$bad" >> "$OUT"
    done
  done
done
