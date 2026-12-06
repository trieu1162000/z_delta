# Artifact

This repository contains the `z_delta` userspace store, kernel template-table
store, page-capture tools, and curated CSV measurements. The quickstart checks
the userspace in/out policy on synthetic dumps; full page-population
reproduction requires an Android or Cuttlefish instance with root access.

## 1. Quickstart (<1 minute)

Dependencies: Linux, Python 3, Zstd development headers, and a C compiler.

```sh
bash scripts/check_quickstart.sh
```

This builds `module/tools/build_zdelta_store.sh`, generates a synthetic
base/app dump pair via `scripts/make_synthetic_dumps.py`, runs the store, and
verifies `bad=0` with a positive gross delta. No Android device, root
privilege, or captured dump is required.

## 2. Curated results

Curated CSVs are in `results/`. Validate schema and summary assertions with:

```sh
python3 scripts/check_results.py
```

| Table | File |
|---|---|
| Actual zram LZ4/Zstd baseline | `zram_baseline.csv` |
| Net store accounting, 3 reps | `store_gate.csv` |
| Kernel store correctness and cost | `kernel_store.csv` |
| Content-search ablation | `content_search.csv` |
| `mmd` system baseline (separate) | `mmd_system.csv` |

## 3. Full reproduction (Android)

Requirements: Android or Cuttlefish with root, `adb`, `zygote64`, `zram`, and
the same eight-application workload described in [`docs/evaluation.md`](docs/evaluation.md).

1. Capture zygote and app pages with `module/tools/page_snapshot.c`.
2. Analyze same-VA templates with `module/tools/analyze_pair.py`.
3. Write the non-exact page population to `zram1` and record `mm_stat`.
4. Build and load the kernel store module:

   ```sh
   KDIR=/path/to/kernel/build bash module/tools/build_zdelta_store_module.sh
   ```

5. Compare the generated measurements against `results/`.

## 4. Reproducibility checks

- `scripts/check_quickstart.sh`: userspace round-trip correctness and positive delta.
- `scripts/check_results.py`: CSV schema and summary invariants.
- `make figures`: recompiles `figures/*.tex` into `docs/figures/*.svg`.

## 5. Unimplemented components

- Swap/zram integration and in-kernel COW-provenance classification.
- Template residency measurement under 128 MiB pressure and a fixed-capacity A/B.
- Real UFS/ARM64 hardware execution and direct Sparrow/AgentZip A/B runs.
