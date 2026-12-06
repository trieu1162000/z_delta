# z_delta

**Zygote-template delta compression for Android compressed memory — prototype.**

[Project page](https://trieu1162000.github.io/z_delta/) ·
[Method](docs/method.md) ·
[Artifact](ARTIFACT.md) ·
[Results](results/) ·
[Paper PDF](https://trieu1162000.github.io/z_delta/assets/paper-m.pdf)

## What it is

Android app pages are forked from a zygote template.  If a private COW page
still resembles its template at the same virtual address, z_delta stores
`Zstd(P XOR T)` instead of `Zstd(P)`; exact shared pages are not stored, and
invalid/evicted templates fall back to the normal compressed page.

## Result (conservative)

On eight AOSP apps × three repetitions, against the same page population:

| Metric | Value |
|---|---:|
| Generic app-only similarity | 1.18–1.51% |
| Template delta, gross | 12.58% |
| **Net vs zram Zstd (template cost charged)** | **9.57%** |
| Effective compressed capacity | +10.6% |
| Kernel store correctness | 0 failures / 6,000 pages |

This is a **compressed-store footprint proxy**, not a total-device-RAM result.
The module is not on the swap path; the COW classifier and swap hook are future
work.  Do not read the table as "9.57% less physical RAM".

## Repository layout

```text
README.md
ARTIFACT.md
CITATION.cff
LICENSE
docs/                 # public method, evaluation, claims, limitations
results/              # curated CSVs behind the paper tables
module/
  README.md
  src/zdelta_store/   # kernel template-table/store prototype
  prototype/          # userspace in/out store + content-search gate
  tools/              # samplers, analyzers, build/run helpers
scripts/              # quickstart and result checks
```

`main` contains code and development docs.  The static academic project page
lives on the separate `gh-pages` branch; paper source and internal notes are
not published.

## Quickstart

Requirements: Linux, Python 3, Zstd development headers, and a C compiler.

```sh
bash scripts/check_quickstart.sh
```

This builds the userspace store, generates synthetic page dumps, runs the full
in/out policy, and checks `bad=0` and a positive saving in under a minute.
See `ARTIFACT.md` for the full reproduction.

## Citation

See `CITATION.cff`.  Paper: *z_delta: Zygote-Template Delta Compression for
Android Compressed Memory* (workshop draft).
