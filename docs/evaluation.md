# Evaluation

The public result is a **compressed-store footprint proxy**, not a
total-device physical-RAM measurement.  Raw curated values are in `results/`.

## Setup

- Android 17 Cuttlefish, Linux 6.18.33, x86_64.
- Eight AOSP apps, three repetitions: Settings, Messaging, DocumentsUI,
  Calendar, Gallery, DeskClock, Dialer, QuickSearchBox.
- Resident anonymous pages captured in the same boot as the zygote dump.
- Exact same-VA pages excluded (already COW-shared).
- zram baseline: the same 46,234 non-exact pages written to `zram1` with no
  swap/writeback; `mm_stat` is in `results/zram_baseline.csv`.
- Zstd level 3; 16 B/page metadata in the accounting; template cost charged
  separately in the conservative net.

## Headline

| Metric | Value |
|---|---:|
| Generic app-only similarity | 1.18–1.51% |
| Template delta, gross | 12.58% |
| **Net vs zram Zstd** | **9.57%** |
| Effective compressed capacity | +10.6% |
| Kernel store verification failures | 0 / 6,000 pages |

See `results/store_gate.csv`, `results/kernel_store.csv`,
`results/content_search.csv`, and `results/mmd_system.csv`.

## Mapping to paper tables

| Paper table | CSV |
|---|---|
| Actual zram baseline | `zram_baseline.csv` |
| Net store accounting / reps | `store_gate.csv` |
| Kernel store | `kernel_store.csv` |
| Content-search ablation | `content_search.csv` |
| mmd system baseline (separate, exploratory) | `mmd_system.csv` |

The mmd table is a system trade-off: lower zram occupancy but flash writeback
and higher hot/cold p95.  It is not a compressed-store baseline and must not
be pooled with the zram table.

## What is not measured

- A swap-path module and a fixed-capacity 128 MiB system A/B.
- Template residency under 128 MiB pressure.
- Full-device physical RAM, real UFS, ARM64, or end-to-end jank/kills.
- A direct Sparrow/AgentZip A/B (no runnable Android/zram artifact for them).
