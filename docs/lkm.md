# Portable loadable module

`module/lkm/` contains a zero-patch companion swap device for Linux 6.18.
It observes fork lineage through scheduler tracepoints, captures the
swap-out virtual address with a kprobe on `try_to_unmap_one()`, snapshots
template pages into a private zsmalloc pool, and exposes `/dev/zdelta0`.
The module is an alternative to the in-tree zram extension: it trades zram
writeback and sysfs integration for deployment on unmodified kernels.

## Build and load

```sh
make -C /path/to/kernel/build M=$PWD/module/lkm modules
insmod module/lkm/z_delta.ko
dev=$(cat /sys/block/zdelta0/dev)
mknod /dev/zdelta0 b ${dev%:*} 0
mkswap /dev/zdelta0
swapon -p 100 /dev/zdelta0
echo <pid> > /sys/kernel/zdelta/register_root
```

The module must be rebuilt against the target kernel's `Module.symvers`.
The tested target is Linux 6.18.33 on Cuttlefish; the same source compiles
against the host 6.18.54 WSL tree.  Locked Android devices with enforced
module signing require the in-tree path or a signed module.

## Controlled result

On a 128 MiB pre-fork workload, five clean repetitions per worker count:

| Workers | zram Zstd (MiB) | Module store (MiB) | Module charged (MiB) | Net | Put (us) | Get (us) |
|---:|---:|---:|---:|---:|---:|---:|
| 4 | 2.84 | 0.150 | 4.16 | -46.5% | 48.8 | 17.4 |
| 8 | 5.34 | 0.305 | 4.43 | 17.0% | 100.0 | 26.0 |
| 16 | 10.34 | 0.617 | 4.95 | 52.2% | 175.6 | 45.4 |

The charged total includes the zsmalloc pool, the 2 MiB uncompressed
template cache, the 1 MiB slot array, and 0.32 MiB registry/hints.  The
module loses at four workers because the fixed cache dominates; it wins at
eight and 16.  The table is the pre-concurrency build.  After replacing the
global lock with per-CPU mutexes, a single 16-worker run measured 35.4/7.9 us
at 2 MiB cache and 23.2/10.3 us at 4 MiB; the full five-repetition matrix
for that build was not collected.

A divergence sweep at eight workers shows the delta path covering 99.8% of
pages at 1--512 bytes changed per page, and the prefilter rejecting it at
2 KiB.  Charged savings against a measured zram baseline are 17.3%, 33.0%,
and 53.3% at 1, 64, and 512 bytes; the 2 KiB and 4 KiB points are 31.3% and
57.8% above baseline because the fixed cache and slot array dominate.  The
exact-reference path is implemented but the controlled workload does not
produce exact pages.
