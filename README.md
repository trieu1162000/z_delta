# z_delta: Zygote-Template Delta Compression for Android Compressed Memory

[![status: research prototype](https://img.shields.io/badge/status-research%20prototype-orange)](#scope-and-limitations)
[![kernel: Linux 6.18](https://img.shields.io/badge/kernel-Linux%206.18-informational)](docs/method.md)
[![license: GPL-2.0-only](https://img.shields.io/badge/license-GPL--2.0--only-blue)](LICENSE)

## Overview

Android application processes fork from a preloaded `zygote64` image. When an
app-private copy-on-write (COW) page `P` diverges from its zygote template `T`
at the same virtual address, `zram` compresses `P` independently and forfeits
template-relative similarity. **z_delta** stores `Zstd(P XOR T)` whenever that
delta plus metadata is smaller than `Zstd(P)`, excluding exact shared pages
(`P == T`) and falling back to normal `Zstd(P)` compression when a template is
missing, evicted, or larger as a delta.

![z_delta system architecture](docs/figures/mechanism.svg)

## Summary of results

Evaluated on eight AOSP applications across three repetitions (Android 17
Cuttlefish, Linux 6.18.33, x86_64) against the same 46,234 non-exact page
population written to `zram1`:

| Metric | Value |
|---|---:|
| Generic app-only similarity | 1.18–1.51% |
| Template delta, gross | 12.58% |
| **Net vs. zram Zstd (template cost charged)** | **9.28% dump / 9.64% store** |
| Effective compressed capacity | +10.6% |
| Kernel store correctness | 0 failures / 6,000 pages |

All values measure compressed-store footprint under a uniform 16 B/page
metadata accounting model with Zstd template cost charged separately in the
9.28% dump and 9.64% store figures. Curated CSVs are in [`results/`](results/).

### Controlled kernel swap-path comparison

A separate 128 MiB comparison exercises the in-tree swap path on Android 17
Cuttlefish.  The workload maps a 16 MiB template, forks 4–16 children,
dirties half of the template in each child, and holds the private pages in
zram0 with `MADV_PAGEOUT`; five interleaved repetitions sample `mm_stat` and
`zdelta_stat` while the pages are stored.

| Children | zram Zstd (MiB) | z_delta store (MiB) | Store saving | Pinned (MiB) | Charged overhead |
|---:|---:|---:|---:|---:|---:|
| 4 | 2.61 | 0.59 | 77.4% | 8.00 | 229.1% |
| 8 | 4.86 | 0.84 | 82.7% | 8.00 | 81.9% |
| 12 | 7.12 | 1.09 | 84.7% | 8.00 | 27.7% |
| 16 | 9.37 | 1.34 | 85.7% | 8.00 | -0.3% |

At 16 children the 8 MiB raw template pin cancels the store saving; the
charged footprint is 9.34 MiB, slightly below the 9.37 MiB zram baseline.
The 85.7% figure is meta-inclusive; the compressed payload is 93.0% smaller.  The workload is synthetic
(one byte changed per page), so 93.0% gross is a best-case bound, not the
57.28% same-VA result on the eight-application population.  The public
snapshot includes the workload and raw counters; the kernel patch is not
included.  Full protocol and accounting:
[`docs/kernel.md`](docs/kernel.md),
[`results/kernel_comparison.csv`](results/kernel_comparison.csv).

### Portable loadable module

`module/lkm/` implements the same representation as a zero-patch companion
swap device.  It tracks fork lineage with scheduler tracepoints, captures
the swap-out virtual address with a kprobe, and keeps compressed template
snapshots in zsmalloc.  On the same 128 MiB workload, five clean repetitions
per worker count:

| Workers | zram Zstd (MiB) | Module store (MiB) | Module charged (MiB) | Net | Put (us) | Get (us) |
|---:|---:|---:|---:|---:|---:|---:|
| 4 | 2.61 | 0.145 | 4.16 | -59.1% | 13.4 | 3.0 |
| 8 | 4.86 | 0.299 | 4.42 | 9.1% | 17.5 | 3.7 |
| 16 | 9.37 | 0.602 | 4.93 | 47.4% | 31.0 | 6.2 |

The charged total includes the zsmalloc pool, the 2 MiB uncompressed
template cache, and 32 B/slot metadata.  The module loses at four workers
because the fixed cache dominates and wins at eight and 16.  It is
source-portable and must be rebuilt per kernel; the in-tree patch remains
the integrated zram baseline.  See [`docs/lkm.md`](docs/lkm.md) and
[`module/lkm/README.md`](module/lkm/README.md).

![Store footprint, savings vs. Zstd, kernel store split, and lookup ablation](docs/figures/result.svg)

## Repository layout

```text
module/       kernel template-table/store, userspace store, samplers, tools
results/      curated CSVs (zram_baseline, store_gate, kernel_store, ablations)
figures/      reproducible LaTeX/TikZ/PGFPlots sources and render script
docs/         method, evaluation, claims, limitations, rendered SVGs
scripts/      quickstart and CSV consistency checks
ARTIFACT.md   reproduction steps and dependencies
```

## Quick start

Requirements: Linux, Python 3, Zstd development headers, and a C compiler.
Regenerating the vector figures additionally requires `pdflatex` and
`pdftocairo`.

```sh
bash scripts/check_quickstart.sh
python3 scripts/check_results.py
make figures
```

`check_quickstart.sh` builds `build/zdelta_store`, generates synthetic base and
application page dumps, executes the in/out policy, and verifies `bad=0` with a
positive delta saving. See [`ARTIFACT.md`](ARTIFACT.md) for Android page capture
and kernel module build instructions.

## Documentation

- [`docs/method.md`](docs/method.md): template pool, eligibility, encode/decode paths.
- [`docs/lkm.md`](docs/lkm.md): portable loadable module, build, runtime, results.
- [`docs/evaluation.md`](docs/evaluation.md): experimental setup, CSV mapping, baseline results.
- [`docs/claims.md`](docs/claims.md): supported findings and explicit non-claims.
- [`docs/limitations.md`](docs/limitations.md): swap-path boundary, residency, and workload scope.

## Scope and limitations

**Swap-path boundary.** The kernel module implements the template table,
delta/page Zstd selection, and hash-keyed byte store with byte-exact restore
verification over 6,000 pages (`bad = 0`).  The in-tree swap-path patch adds
COW-provenance classification and zram integration; the controlled 128 MiB
comparison is in [`docs/kernel.md`](docs/kernel.md).  The public snapshot does
not include the patch.

**Accounting and residency envelope.** Gross savings (12.58%) assume live
referenceable `zygote64` templates (1,201 pages, ~1.05 MB Zstd). Charging
template storage separately yields 9.28% dump and 9.64% store savings (+10.6% effective
capacity) under a 16 B/page metadata model that excludes store allocator
fragmentation.  The controlled comparison pins raw templates; the
eight-application residency probe runs at idle.

**Platform and workload scope.** Data come from one capture boot of eight AOSP
applications on Android 17 Cuttlefish (Linux 6.18.33, x86_64); virtual
addresses are boot-local and require runtime table construction. Hardware ARM64
validation on vendor kernels and direct runnable comparisons against
AgentZip and Sparrow remain open.

## Citation

If you use this prototype or dataset, cite [`CITATION.cff`](CITATION.cff) or
use:

```bibtex
@software{z_delta2026,
  title  = {z\_delta: Zygote-Template Delta Compression for Android Compressed Memory},
  author = {{z\_delta contributors}},
  year   = {2026},
  url    = {https://github.com/trieu1162000/z_delta}
}
```

## License

Source code in `module/` is GPL-2.0-only; documentation and figures are
CC BY 4.0. See [`LICENSE`](LICENSE).
