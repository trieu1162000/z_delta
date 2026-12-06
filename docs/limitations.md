# Limitations

**Swap-path boundary.** The kernel module implements the template table,
delta/page Zstd selection, and hash-keyed byte store over 6,000 test pages
(`bad = 0`). It lacks a VMA/COW-provenance classifier and swap/zram hook, so
physical RAM savings at fixed 128 MiB capacity (`mem_used_total` A/B) are
unmeasured.

**Accounting and residency envelope.** The 9.57% net figure (+10.6% effective
capacity) reflects a 16 B/page metadata model and separate Zstd template cost
while omitting store allocator fragmentation. The 12.58% gross figure assumes
live referenceable templates; template residency under 128 MiB memory pressure
is unmeasured.

**Platform and workload scope.** Zygote virtual addresses are boot-local, so
the template table must be built at runtime. Measurements come from one capture
boot of eight AOSP apps on x86_64 Cuttlefish (Linux 6.18.33); physical ARM64/UFS
execution and direct A/B comparisons against AgentZip and Sparrow remain open.
