# Limitations

- **Store, not swap.** The kernel prototype has no VMA/COW classifier and no
  swap/zram hook.  It demonstrates the in-kernel compression/store path only.
- **Proxy metric.** The 9.57% is a compressed-store footprint result under a
  common 16 B/page metadata model.  The store allocator overhead and the
  system `mem_used_total` A/B are not measured.
- **Template residency.** The 12.58% gross assumes resident/referenceable
  templates.  Under 128 MiB pressure, template residency is unmeasured; if
  templates must be copied, the net falls to 9.57%.
- **No fixed-capacity pressure.** The zram baseline uses a 256 MiB device to
  hold the page population; it is not a 128 MiB OOM/kill experiment.
- **Boot-local addresses.** Zygote VA addresses are not stable across boots;
  the table must be built at runtime.  The dataset is from one capture boot.
- **Prior art.** Template-relative delta (AgentZip) and similar-page dedup
  (Sparrow) overlap; this is a system measurement/prototype, not a new
  compression mechanism.
- **No hardware module.** SA8155/vendor kernels are a future userspace
  characterization; the 6.18 module does not run there as-is.
