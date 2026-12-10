# Evaluation

## Five-repetition setup

The Stage A five-repetition matrix runs the portable module on Cuttlefish
(Linux 6.18.33-cf618+, x86_64, four vCPUs, 4 GiB class guest). It uses three
available arms: `zram-lz4`, `zram-zstd`, and `z_delta`. The guest has no zstd
CLI and no KSM, so `zram-zstd-dict` and `ksm+zram-zstd` are not measured. The
matrix is five repetitions of CPython pre-fork at N=4/8 and 50/75%, Redis
snapshot at 5/20/50% mutation, guardrail single/forkexec, and the 256/512/1024
page cache sweep.

All tables report **median [Q1–Q3]** from
`results/reps5-proto/summary_reps5.csv`. Charged saving is relative to
`zram-zstd`; negative values mean the z_delta charged total is larger.

## CPython pre-fork

| Config | zram-zstd MiB | z_delta MiB | zsmalloc MiB | Charged | Effective | Delta | Put µs | Get µs |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| N=4, 50% | 45.85 | 43.07 [43.07–43.16] | 35.32 [35.32–35.41] | +6.07 [5.57–6.21]% | 1.909 [1.869–1.912] | 99.66 [99.66–99.73]% | 23.168 [20.390–26.333] | 1.891 [1.402–2.863] |
| N=4, 75% | 21.92 | 28.79 [28.74–28.83] | 21.04 [20.99–21.08] | −31.66 [−31.97–−31.31]% | 1.342 [1.341–1.344] | 99.91 [99.64–99.93]% | 26.936 [22.311–27.055] | 0.202 [0.181–0.360] |
| N=8, 50% | 65.45 | 43.87 [43.56–43.93] | 36.12 [35.81–36.18] | +32.55 [32.52–33.45]% | 2.710 [2.613–2.737] | 99.36 [99.27–99.41]% | 28.907 [27.557–38.478] | 3.377 [1.784–5.239] |
| N=8, 75% | 37.21 | 42.16 [41.95–42.44] | 34.41 [34.20–34.69] | −14.03 [−18.35–−12.53]% | 1.562 [1.539–1.577] | 99.45 [99.30–99.48]% | 24.001 [21.811–32.004] | 0.372 [0.343–0.566] |

The two 75% cells are below break-even. The delta path covers essentially all
eligible pages, but the fixed metadata and template/cache cost exceed the
compressed payload saved at that mutation profile. The 50% cells are positive
at both worker counts; N=8/50% is the strongest result.

## Redis snapshot

| Mutation | zram-zstd MiB | z_delta MiB | zsmalloc MiB | Charged | Effective | Delta | Put µs | Get µs |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| 5% | 55.75 | 59.89 [59.87–59.89] | 52.14 [52.12–52.14] | −7.38 [−7.44–−7.35]% | 1.785 [1.722–1.786] | 99.57 [99.52–99.58]% | 15.833 [14.829–17.138] | 2.012 [1.956–2.695] |
| 20% | 63.41 | 60.08 [60.05–60.22] | 52.33 [52.30–52.47] | +5.03 [−1.69–5.38]% | 2.013 [2.012–2.015] | 99.67 [99.58–99.71]% | 16.400 [15.158–20.520] | 2.405 [2.129–5.392] |
| 50% | 65.14 | 60.10 [60.08–60.14] | 52.35 [52.33–52.39] | +7.77 [6.07–8.27]% | 2.078 [2.047–2.083] | 99.55 [99.48–99.59]% | 16.427 [14.367–16.537] | 2.026 [2.016–2.322] |

zsmalloc stays within 52.14–52.35 MiB across mutation levels. The 5% point is
below break-even because the payload is already close to the fixed cost; 20%
and 50% are positive.

## Guardrail

| Case | Baseline throughput | Module throughput | Median throughput change | Reported overhead |
|---|---:|---:|---:|---:|
| single | 58,715.7 | 57,784.2 | −1.59% | jittered; per-run IQR spans negative values |
| forkexec | 68.25 | 66.59 | — | +3.72% [1.05–4.71] |

The single-process guardrail has substantial Cuttlefish VM jitter. Reporting a
single overhead percentage would overstate the effect; the median throughput
comparison is −1.59%. The forkexec path is +3.72% at the median. Neither row
changes the compressed-footprint result.

## LRU sensitivity

| Cache | Total MiB | zsmalloc MiB | Delta | Put µs | Get µs | Hit rate |
|---:|---:|---:|---:|---:|---:|---:|
| 1 MiB | 43.93 [43.90–45.18] | 36.18 [36.15–37.43] | 94.25 [93.70–99.31]% | 32.38 [31.39–33.86] | 3.568 [2.142–4.263] | 46.28% |
| 2 MiB | 44.95 [44.64–45.26] | 36.20 [35.89–36.51] | 98.81 [95.30–99.20]% | 22.58 [20.64–26.77] | 2.103 [1.252–3.270] | 47.10% |
| 4 MiB | 46.82 [46.74–47.07] | 36.07 [35.99–36.32] | 98.55 [97.67–99.40]% | 26.55 [18.67–33.44] | 2.624 [1.631–4.243] | 49.23% |

The 1 MiB cache has the lowest total charged footprint. The P99 latency and
throughput samples vary with the VM; the cache comparison is primarily a
memory result.

## Content-similarity boundary

The guest proxy runs with zlib because the guest has no zstd CLI. A host rerun
with zstd 1.5.7 is saved separately as
`content_similarity_proxy_zstd.csv`.

| Mutation | Guest zlib sim/VA | Host zstd sim/VA | Host VA delta hits |
|---:|---:|---:|---:|
| 1 B | 7.622× / 7.622× | 14.454× / 14.454× | 509 |
| 64 B | 7.141× / 7.141× | 12.974× / 12.974× | 512 |
| 512 B | 5.071× / 5.071× | 7.585× / 7.585× | 512 |
| 2 KiB | 2.588× / 1.596× | 3.124× / 1.762× | 0 |

The 2 KiB boundary is visible in both runs. The module's 55% sampled-word
prefilter rejects this mutation class instead of compressing both
representations.

## Metadata breakdown

For a 512 MiB disk, `verify=1`, 32,768 template slots, and 131,072 page slots:

| Component | verify=1 | verify=0 |
|---|---:|---:|
| Slot array (16 B) | 2.00 MiB | 2.00 MiB |
| Template records (72 B) | 2.25 MiB | 2.25 MiB |
| Per-slot locks | 0.50 MiB | 0.50 MiB |
| Verify hashes (8 B/slot) | 1.00 MiB | 0.00 MiB |
| Fallback zram slots | 1.00 MiB | 1.00 MiB |
| **slot_meta subtotal** | **6.75 MiB** | **5.75 MiB** |
| Uncompressed cache (256 pages) | 1.00 MiB | 1.00 MiB |
| **Total including cache** | **7.75 MiB** | **6.75 MiB** |

`verify_meta_bytes` is 1,048,576 B with verification and zero without it. The
5.75 MiB verify=0 subtotal is the slot metadata without the separate 1 MiB
cache; the full verify=0 envelope including cache is 6.75 MiB.

## Android userspace background

The earlier Android userspace characterization remains a separate result. On
eight AOSP applications across three repetitions, it measured 1.18–1.51%
generic app-only similarity, 12.58% gross template-delta saving, 9.28% net in
the dump analysis and 9.64% net in the userspace store, with zero verification
failures over 6,000 kernel-store pages. Those numbers use a different page
population and accounting model from the five-repetition Linux LKM matrix.

## Unmeasured dimensions

- CloudLab x86_64 and Raspberry Pi 4 4 GiB bare-metal runs.
- `zram-zstd-dict` and `ksm+zram-zstd` on a guest with zstd CLI and KSM.
- Sustained pressure beyond the controlled 512 MiB swap device.
- Interactive application jank and device-wide physical-RAM savings.
