# z_delta: Zero-Patch Fork-Lineage Delta Compression for Compressed Swap

[![status: research prototype](https://img.shields.io/badge/status-research%20prototype-orange)](#scope-and-limitations)
[![kernel: Linux 6.18](https://img.shields.io/badge/kernel-Linux%206.18-informational)](docs/method.md)
[![license: GPL-2.0-only](https://img.shields.io/badge/license-GPL--2.0--only-blue)](LICENSE)

## Overview

z_delta targets anonymous copy-on-write (COW) pages that retain a
same-virtual-address relationship to a parent or zygote image. The project
includes two pieces:

- an Android userspace characterization of zygote-relative redundancy after
  zram compression, and
- a zero-patch Linux loadable module that implements fork-lineage tracking,
  template capture, and a companion compressed swap device.

For a private page `P` and its same-VA template `T`, the userspace proxy
selects `min(Zstd(P XOR T), Zstd(P))`. The loadable module uses a 64-sample
match prefilter at `theta_hi = 55%` and compresses the selected representation
once. Exact pages become references to an immutable template, and missing or
ineligible templates fall back to a normal compressed page.

The portable module tracks lineage with scheduler tracepoints, captures
template candidates from the anonymous reverse-mapping path with a kprobe,
reclaims unreferenced templates by reference count, and recycles inactive
roots with 32-bit epochs. It does not require a kernel patch; build it against
the target kernel's headers and symbol table.

## Android userspace characterization

On eight AOSP applications across three repetitions (Android 17 Cuttlefish,
Linux 6.18.33, x86_64), the userspace proxy measured the following compressed
store results on 46,234 non-exact pages:

| Metric | Value |
|---|---:|
| Generic app-only similarity | 1.18–1.51% |
| Template delta, gross | 12.58% |
| Net vs. zram Zstd, dump / store | 9.28% / 9.64% |
| Effective compressed capacity | +10.6% |
| Kernel store correctness | 0 failures / 6,000 pages |

These numbers characterize the userspace page population. They are separate
from the portable Linux module measurements below and use a 16 B/page
accounting model with template cost charged separately in the net figures.

## Portable module: five-repetition Linux results

The `results/reps5-proto/` snapshot contains five repetitions of the portable
module on Cuttlefish (Linux 6.18.33-cf618+, x86_64, four vCPUs, 4 GiB class
guest). The matrix has three arms: `zram-lz4`, `zram-zstd`, and `z_delta`.
The guest lacks the zstd CLI and KSM, so `zram-zstd-dict` and
`ksm+zram-zstd` are not part of this run.

Values are medians. Charged saving is relative to `zram-zstd`; negative values
mean z_delta's charged total is larger than the baseline.

| Workload | Configuration | zram-zstd (MiB) | z_delta (MiB) | Charged |
|---|---:|---:|---:|---:|
| CPython pre-fork | N=4, 50% | 45.85 | 43.07 | **+6.07%** |
| CPython pre-fork | N=4, 75% | 21.92 | 28.79 | **−31.66%** |
| CPython pre-fork | N=8, 50% | 65.45 | 43.87 | **+32.55%** |
| CPython pre-fork | N=8, 75% | 37.21 | 42.16 | **−14.03%** |
| Redis snapshot | 5% mutation | 55.75 | 59.89 | **−7.38%** |
| Redis snapshot | 20% mutation | 63.41 | 60.08 | **+5.03%** |
| Redis snapshot | 50% mutation | 65.14 | 60.10 | **+7.77%** |

The delta path covers 99.36–99.91% of CPython pages and 99.55–99.67% of Redis
pages in these cells. The charged break-even is negative at both 75% CPython
cells and at Redis 5%: fixed metadata and template/cache cost exceed the
saved compressed payload at those points.

### Guardrail, cache, and proxy observations

| Observation | Result |
|---|---:|
| Fork/exec guardrail overhead, median | +3.72% |
| Single-process median throughput | −1.59% (VM jitter) |
| LRU total, 1 / 2 / 4 MiB cache | 43.93 / 44.95 / 46.82 MiB |
| Proxy ratio, 1 B / 64 B / 512 B (host zstd) | 14.45× / 12.97× / 7.59× |
| Proxy boundary, 2 KiB | 1.76× VA vs. 3.12× similarity |

The single-process guardrail has substantial per-run latency jitter on the
Cuttlefish VM; the median-throughput comparison is reported instead of a
single-repetition overhead percentage.

### Metadata breakdown

The 512 MiB module configuration uses a 16 B slot, a 72 B template record, and
a 256-page (1 MiB) uncompressed template cache:

| Component | Size |
|---|---:|
| Slot array, 16 B × 131,072 | 2.00 MiB |
| Template records, 72 B × 32,768 | 2.25 MiB |
| Per-slot locks | 0.50 MiB |
| Verify hashes, `verify=1` | 1.00 MiB |
| Fallback zram slot metadata | 1.00 MiB |
| Uncompressed template cache | 1.00 MiB |

The verifier-inclusive metadata envelope is 7.75 MiB. Disabling the verifier
removes the 1.00 MiB hash array; the cache remains a separate 1.00 MiB cost.
See [`docs/evaluation.md`](docs/evaluation.md) for the per-cell medians and
interquartile ranges.

## Repository layout

```text
module/       portable loadable module and workload tools
results/      curated historical CSVs and the reps5-proto snapshot
figures/      reproducible figure sources and render script
docs/         method, LKM design, evaluation, claims, limitations
scripts/      quickstart and CSV consistency checks
ARTIFACT.md   reproduction steps and dependencies
```

## Quick start

Requirements: Linux, Python 3, Zstd development headers, and a C compiler.
Regenerating vector figures additionally requires `pdflatex` and
`pdftocairo`.

```sh
bash scripts/check_quickstart.sh
python3 scripts/check_results.py
make figures
```

`check_quickstart.sh` builds the userspace store, generates synthetic page
dumps, runs the in/out policy, and verifies `bad=0` with a positive delta
saving. `check_results.py` validates the curated CSVs, the six
`results/reps5-proto/` CSVs, row counts, zero integrity counters, and finite
non-empty fields. See [`ARTIFACT.md`](ARTIFACT.md) for build and device
instructions.

## Documentation

- [`docs/method.md`](docs/method.md): userspace proxy and kernel encode/decode selection.
- [`docs/lkm.md`](docs/lkm.md): portable LKM design, runtime, counters, and results.
- [`docs/evaluation.md`](docs/evaluation.md): five-repetition setup and breakdown.
- [`docs/claims.md`](docs/claims.md): supported findings and boundaries.
- [`docs/limitations.md`](docs/limitations.md): platform, workload, and measurement limits.

## Scope and limitations

The module is tested on Cuttlefish with Linux 6.18.33-cf618+ and compiles
against host 6.18.54. It is source-portable, not binary-portable: rebuild per
kernel and symbol table. The target guest does not provide the zstd CLI or
KSM, so the dictionary and KSM arms are not measured. CloudLab x86_64 and
Raspberry Pi 4 bare-metal measurements are not yet collected. The Android
8-app userspace characterization is a separate result and does not establish
a device-wide physical-RAM reduction.

Template addresses are boot-local and the registry is rebuilt per boot.
Locked Android devices with enforced module signing require the in-tree path
or a signed module. File-backed and shared-memory pages are outside the
anonymous swap path.

## Citation

If you use this prototype or dataset, cite [`CITATION.cff`](CITATION.cff) or
use:

```bibtex
@software{z_delta2026,
  title  = {z\_delta: Zero-Patch Fork-Lineage Delta Compression for Compressed Swap},
  author = {{z\_delta contributors}},
  year   = {2026},
  url    = {https://github.com/trieu1162000/z_delta}
}
```

## License

Source code in `module/` is GPL-2.0-only; documentation and figures are
CC BY 4.0. See [`LICENSE`](LICENSE).
