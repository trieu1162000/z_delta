# Claims and non-claims

## Supported by the current evidence

1. On the measured 8-app page population, generic app-only similarity saves
   only 1.18–1.51% after zram; it is not sufficient.
2. A zygote-template same-VA delta saves **12.58% gross** and **9.57% net**
   versus zram Zstd when the template cost is charged; the effective
   compressed capacity is **+10.6%**.
3. The kernel store prototype round-trips 6,000 pages with **zero**
   verification failures; it is a store, not a swap hook.
4. Content-only template search is worse than same-VA (4.44%/6.85% vs 8.59%)
   and is rejected.
5. mmd lowers zram occupancy but adds flash writeback and latency; it is a
   separate system trade-off.

## Not claimed

- A full zram replacement, swap integration, or end-to-end physical-RAM
  reduction.
- A net gain of at least 10% (the charged net is 9.57%).
- Beat AgentZip or Sparrow; template-delta and similar-page dedup are prior
  art.  No direct A/B is available.
- Real-UFS/ARM/SA8155 module results.  SA8155 userspace characterization is a
  possible extension, not evidence for the 6.18 module.
- Generality outside Android/zygote/COW workloads.
