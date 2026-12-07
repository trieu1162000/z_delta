# Claims and non-claims

## Supported findings

1. On the measured 8-app page population, generic app-only similarity saves
   1.18–1.51% after `zram`.
2. A zygote-template same-VA delta saves **12.58% gross** in the userspace
   proxy and **9.28% net** in the dump analysis (9.64% in the userspace store)
   versus `zram` Zstd when template cost is charged separately (+10.6% effective
   compressed capacity).
3. The kernel store prototype round-trips 6,000 pages with **zero**
   verification failures.
4. Content-only template search underperforms same-VA lookup (4.44%/6.85% vs.
   8.59% on the ablation subset) and is excluded from the policy.
5. `mmd` lowers `zram` occupancy at the cost of flash writeback and higher
   read latency, representing a distinct memory-tiering trade-off.
6. In the controlled 128 MiB swap-path comparison, the z_delta store is
   77.4% smaller than zram Zstd at 16 children; the 8 MiB raw template pin
   makes the charged footprint equal to the baseline at 16 children and
   211.1/75.0/25.5% higher at 4/8/12.  Every cell reports zero verification
   failures.  With the verifier disabled, per-page put latency is 5.03 us
   versus 3.97 us and per-page get latency is 2.97 us versus 1.45 us; the
   verifier raises put/get to 7.16/3.50 us.

## Out of scope

- Device-wide physical-RAM reduction beyond the controlled comparison, or a
  full `zram` replacement.
- Net savings at or above 10% (template-charged net is 9.28% dump, 9.64% store).
- Direct numerical comparison with AgentZip or Sparrow (no runnable Android
  artifacts are available).
- Hardware validation on physical ARM64/UFS devices.
