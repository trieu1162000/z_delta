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
| 4 | 2.84 | 0.145 | 4.16 | -46.4% | 13.4 | 3.0 |
| 8 | 5.34 | 0.299 | 4.42 | 17.2% | 17.5 | 3.7 |
| 16 | 10.34 | 0.602 | 4.93 | 52.4% | 31.0 | 6.2 |

The charged total includes the zsmalloc pool, the 2 MiB uncompressed
template cache, the 1 MiB slot array, and 0.32 MiB registry/hints.  The
module loses at four workers because the fixed cache dominates; it wins at
eight and 16.  The table is the per-CPU build.  A single 4 MiB-cache run measured 23.2/10.3 us
at 16 workers; the 2 MiB cache remains the main configuration.

A divergence sweep at eight workers shows the delta path covering 99.8% of
pages at 1--512 bytes changed per page, and the prefilter rejecting it at
2 KiB.  Charged savings against a measured zram baseline are 17.3%, 17.9%, and 42.6% at 1, 64, and 512 bytes; the 2 KiB point saves 37.1%
and the incompressible 4 KiB point is 2.1% above baseline because the fixed
cache and slot array dominate.  The
exact-reference path is implemented but the controlled workload does not
produce exact pages.
