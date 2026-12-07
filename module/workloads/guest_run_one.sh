#!/system/bin/sh
# One matrix cell: configure zram, run the COW workload in hold mode, sample
# the compressed store while the pages are swapped out, then let the children
# read back and verify.
arm=$1
rep=$2
n=$3
reg=$4
swapoff /dev/block/zram0 2>/dev/null
echo 1 > /sys/block/zram0/reset
echo 134217728 > /sys/block/zram0/disksize
echo zstd > /sys/block/zram0/comp_algorithm
mkswap /dev/block/zram0 >/dev/null 2>&1
swapon -p 100 /dev/block/zram0
if [ "$reg" = "register" ]; then
  R=register
else
  R=none
  # Retire templates from a previous z_delta cell; the baseline must not
  # inherit pinned templates.
  echo 1 > /sys/kernel/mm/zdelta/register_zygote
fi
/data/local/tmp/zdtest hold "$n" 16 50 1 $R 10 > /data/local/tmp/zd.out 2>&1 &
P=$!
for i in $(seq 1 60); do
  grep -q ALL_STORED /data/local/tmp/zd.out && break
  sleep 1
done
echo "MM $(cat /sys/block/zram0/mm_stat)"
echo "ZD_HOLD"
cat /sys/block/zram0/zdelta_stat
echo "ZD_HOLD_END"
wait $P
echo "ZD_POST"
cat /sys/block/zram0/zdelta_stat
echo "ZD_POST_END"
echo "OUT"
cat /data/local/tmp/zd.out
echo "OUTEND"
swapoff /dev/block/zram0 2>/dev/null
