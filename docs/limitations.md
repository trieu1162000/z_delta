# Limitations

## Measurement envelope

The five-repetition results come from Cuttlefish on Linux
6.18.33-cf618+, x86_64, four vCPUs, and a 4 GiB class guest. They use a
512 MiB swap device and five repetitions per cell. The guest has neither the
zstd CLI nor KSM, so `zram-zstd-dict` and `ksm+zram-zstd` are absent. The
three measured arms are `zram-lz4`, `zram-zstd`, and `z_delta`.

The single-process guardrail has high VM jitter. Its median throughput change
is −1.59%, while individual repetitions vary widely. The forkexec guardrail
is +3.72% at the median. Both are reported separately from compressed-footprint
savings.

## Break-even

The charged result is negative at CPython N=4/75% (−31.66%), CPython N=8/75%
(−14.03%), and Redis 5% (−7.38%). These cells show where fixed slot/template
metadata and the 1 MiB cache exceed the saved compressed payload. The delta
path can still cover 99%+ of pages in the same cell. Any deployment policy
must account for this fixed-cost envelope rather than select only by delta
share.

## Platform and portability

The module is source-portable but tied to a target kernel's symbol table and
vermagic. It is tested on the 6.18.33-cf618+ target and compiles against host
6.18.54. The kprobe requires `try_to_unmap_one()` to remain symbol-resolvable
and non-inlined. Locked Android devices with enforced module signing require
the in-tree path or a signed module. The block device does not implement zram
writeback, multi-compressor selection, or zram sysfs controls.

## Workload scope

The Linux matrix uses CPython pre-fork and Redis-style snapshot workloads; it
is not a Gunicorn, Redis daemon, or memcached run. The Android userspace
characterization uses eight captured AOSP applications and is separate from
the five-repetition LKM matrix. Real application services and interactive
device behavior remain unmeasured.

## Missing baselines and hardware

`zram-zstd-dict` and `ksm+zram-zstd` require guest capabilities absent from
this image. CloudLab x86_64 and Raspberry Pi 4 4 GiB bare-metal runs are not
included. Template residency under sustained pressure, device-wide physical-RAM
savings, ARM64 vendor kernels, and end-to-end application jank remain open.
