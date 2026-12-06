# Evaluation

The reported measurements evaluate compressed-store footprint on a captured
page population. Raw curated CSVs are in [`../results/`](../results/).

## Setup

- Android 17 Cuttlefish, Linux 6.18.33, x86_64.
- Eight AOSP applications across three repetitions: Settings, Messaging,
  DocumentsUI, Calendar, Gallery, DeskClock, Dialer, and QuickSearchBox.
- Resident anonymous pages captured in the same boot as the `zygote64` dump;
  exact same-VA pages (`P == T`) are excluded as already COW-shared.
- `zram` baseline: the same 46,234 non-exact pages written to `zram1` without
  swap writeback (`mm_stat` recorded in `results/zram_baseline.csv`).
- Zstd level 3 with 16 B/page metadata in the accounting; template cost is
  charged separately in the 9.57% net figure.

## Summary

| Metric | Value |
|---|---:|
| Generic app-only similarity | 1.18–1.51% |
| Template delta, gross | 12.58% |
| **Net vs. zram Zstd** | **9.57%** |
| Effective compressed capacity | +10.6% |
| Kernel store verification failures | 0 / 6,000 pages |

![Store footprint, savings vs. Zstd, kernel store split, and lookup ablation](figures/result.svg)

## Result CSV mapping

| Evaluation table | CSV |
|---|---|
| Actual `zram` baseline | `zram_baseline.csv` |
| Net store accounting (3 reps) | `store_gate.csv` |
| Kernel store | `kernel_store.csv` |
| Content-search ablation | `content_search.csv` |
| `mmd` system baseline (separate) | `mmd_system.csv` |

The `mmd` measurements capture flash writeback and hot/cold p95 latency as an
exploratory system trade-off and remain separate from the `zram` compressed-store
comparison.

## Unmeasured dimensions

- Swap-path integration and a fixed-capacity 128 MiB system A/B.
- Template residency under 128 MiB memory pressure.
- Full-device physical RAM, ARM64/UFS hardware, and end-to-end app jank.
- Direct Sparrow or AgentZip A/B execution on Android `zram`.
