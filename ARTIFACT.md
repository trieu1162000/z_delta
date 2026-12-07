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
| Controlled swap-path comparison, 40 cells | `kernel_comparison.csv` |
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

### Controlled swap-path comparison

The 128 MiB comparison uses a synthetic 16 MiB template on Android 17
Cuttlefish.  On a rooted guest with the z_delta kernel and
`/sys/kernel/mm/zdelta/register_zygote` present:

```sh
ADB=adb SERIAL=127.0.0.1:6520 bash module/workloads/run_swap_comparison.sh
```

The script builds `module/workloads/zdtest.c`, runs 4–16 children for
`zram-zstd` and `z_delta`, five interleaved repetitions, and writes
`results/kernel_comparison_repro.csv`.  The curated run is
`results/kernel_comparison.csv`; the protocol, accounting, and limits are in
[`docs/kernel.md`](docs/kernel.md).

## 4. Reproducibility checks

- `scripts/check_quickstart.sh`: userspace round-trip correctness and positive delta.
- `scripts/check_results.py`: CSV schema and summary invariants.
- `make figures`: recompiles `figures/*.tex` into `docs/figures/*.svg`.

## 5. Scope and boundaries

- The in-tree swap-path patch is not included in this snapshot; the controlled
  comparison workload and raw counters are.
- Template residency under 128 MiB pressure: the controlled comparison pins raw
  templates; the eight-application probe runs at idle.
- Real UFS/ARM64 hardware execution and direct Sparrow/AgentZip comparisons are
  not included.
