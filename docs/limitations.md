# Limitations

**Swap-path boundary.** The kernel module implements the template table,
delta/page Zstd selection, and hash-keyed byte store over 6,000 test pages
(`bad = 0`).  The in-tree swap-path patch adds VMA/COW provenance and zram
integration; the public snapshot includes the controlled 128 MiB comparison
but not the patch.  The eight-application result remains a userspace
compressed-store measurement.

**Accounting and residency envelope.** The 9.28% dump and 9.64% store figures (+10.6% effective
capacity) reflects a 16 B/page metadata model and separate Zstd template cost
while omitting store allocator fragmentation.  The 12.58% gross figure assumes
live referenceable templates.  The controlled comparison pins raw templates;
the eight-application residency probe runs at idle.

**Platform and workload scope.** Zygote virtual addresses are boot-local, so
the template table must be built at runtime. Measurements come from one capture
boot of eight AOSP apps on x86_64 Cuttlefish (Linux 6.18.33); physical ARM64/UFS
execution and direct comparisons against AgentZip and Sparrow remain open.
