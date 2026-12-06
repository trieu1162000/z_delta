# Claims and non-claims

## Supported findings

1. On the measured 8-app page population, generic app-only similarity saves
   1.18–1.51% after `zram`.
2. A zygote-template same-VA delta saves **12.58% gross** and **9.57% net**
   versus `zram` Zstd when template cost is charged separately (+10.6% effective
   compressed capacity).
3. The kernel store prototype round-trips 6,000 pages with **zero**
   verification failures.
4. Content-only template search underperforms same-VA lookup (4.44%/6.85% vs.
   8.59% on the ablation subset) and is excluded from the policy.
5. `mmd` lowers `zram` occupancy at the cost of flash writeback and higher
   read latency, representing a distinct memory-tiering trade-off.

## Out of scope

- Full `zram` replacement, swap-path integration, or device-wide physical-RAM
  reduction (`mem_used_total` A/B).
- Net savings at or above 10% (template-charged net is 9.57%).
- Direct numerical comparison with AgentZip or Sparrow (no runnable Android
  artifacts are available).
- Hardware validation on physical ARM64/UFS devices.
