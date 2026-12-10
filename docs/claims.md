# Claims and non-claims

## Supported findings

1. On the five-repetition Linux LKM matrix, CPython pre-fork is positive at
   N=4/50% (+6.07% charged) and N=8/50% (+32.55% charged), but negative at
   N=4/75% (−31.66%) and N=8/75% (−14.03%). The 75% cells are a measured
   break-even boundary, not an omitted result.
2. Redis snapshot is −7.38% at 5% mutation, +5.03% at 20%, and +7.77% at 50%.
   zsmalloc remains within 52.14–52.35 MiB across those cells.
3. The delta path covers 99.36–99.91% of CPython pages and 99.55–99.67% of
   Redis pages. A high delta share does not guarantee a positive charged
   footprint; fixed metadata and template/cache cost dominate the low-mutation
   cells.
4. The 512 MiB verifier-inclusive metadata envelope is 7.75 MiB: 2.00 MiB
   slots, 2.25 MiB templates, 0.50 MiB locks, 1.00 MiB verify hashes, 1.00 MiB
   fallback zram slots, and 1.00 MiB cache. With `verify=0`, the slot-metadata
   subtotal is 5.75 MiB; the cache is a separate 1.00 MiB cost.
5. The guardrail forkexec arm is +3.72% at the median. Single-process
   throughput changes by −1.59% at the median; Cuttlefish VM jitter makes a
   single per-run overhead percentage misleading.
6. The 1 MiB cache has the lowest five-repetition total charged footprint
   (43.93 MiB median) and is the default. Larger caches increase total memory
   in this matrix.
7. The host-zstd content proxy reports 14.45×/12.97×/7.59× VA compression at
   1/64/512 B mutation and 1.76× at 2 KiB, where the module prefilter rejects
   the candidate class. The guest zlib run is reported separately.
8. The earlier Android userspace characterization remains valid as separate
   evidence: 1.18–1.51% generic app-only similarity, 12.58% gross template
   delta, and 9.28%/9.64% net after charging template cost.

## Out of scope

- A claim that z_delta replaces zram or reduces device-wide physical RAM.
- Positive savings at all mutation rates: 75% CPython and Redis 5% are below
  break-even.
- `zram-zstd-dict` or `ksm+zram-zstd` results on this guest; it lacks the zstd
  CLI and KSM.
- CloudLab x86_64 or Raspberry Pi 4 bare-metal results; those runs are not yet
  collected.
- A direct runnable comparison with AgentZip or Sparrow on the same Android
  stack.
- Persisting template addresses across reboots; addresses are boot-local.
