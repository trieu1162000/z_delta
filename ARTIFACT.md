# Artifact

This repository is a **prototype**, not a full zram replacement.  The quickstart
checks the userspace in/out policy without Android.  Full page-population
reproduction requires an Android/Cuttlefish device with root and the captured
zygote/app page populations.

## 1. Quickstart (<1 minute)

Dependencies: Linux, Python 3, Zstd development headers, C compiler.

```sh
bash scripts/check_quickstart.sh
```

It builds `module/tools/build_zdelta_store.sh`, generates a synthetic base/app
dump pair with `scripts/make_synthetic_dumps.py`, runs the full store, and
checks correctness.  Expected shape:

```text
pages=<N> exact=1 delta=1 normal=2
bad=0
gross=<positive>
```

No device, no root, and no raw Android data are required.

## 2. Curated results

The CSVs behind the paper tables are in `results/`.  Validate them with:

```sh
python3 scripts/check_results.py
```

| Table | File |
|---|---|
| Actual zram LZ4/Zstd baseline | `zram_baseline.csv` |
| Net store accounting, 3 reps | `store_gate.csv` |
| Kernel store correctness/cost | `kernel_store.csv` |
| Content-search ablation | `content_search.csv` |
| mmd system baseline (separate) | `mmd_system.csv` |

## 3. Full reproduction (Android)

Requirements: Android/Cuttlefish with root, `adb`, `zygote64`, zram, and the
same 8-app workload.  Follow `docs/evaluation.md`.

1. Capture zygote + app pages with `module/tools/page_snapshot.c`.
2. Analyze same-VA templates with `module/tools/analyze_pair.py`.
3. Write the non-exact page population to `zram1` and record `mm_stat`.
4. Build/load the kernel store with:

   ```sh
   KDIR=/path/to/kernel/build bash module/tools/build_zdelta_store_module.sh
   ```

   The module is not a swap hook; it has no VMA/COW classifier.

5. Compare the resulting CSVs with `results/`.

Estimated runtime: page capture and analysis are minutes; the kernel module
build depends on the kernel tree.  A fixed-capacity 128 MiB system A/B is
**not** part of this artifact.

## 4. Reproducibility checks

- `scripts/check_quickstart.sh`: userspace correctness and a positive delta.
- `scripts/check_results.py`: CSV schema and headline rows.
- Paper PDF/figure regeneration is intentionally kept out of `main`; the
  public PDF is on the project page.

## 5. What is not reproduced

- Real-UFS/ARM hardware and a full-device physical-RAM claim.
- Swap/zram integration; the kernel store does not intercept swap.
- Template residency under pressure.
- A direct Sparrow/AgentZip A/B.

## 6. Branches

- `main`: code, docs, curated results.
- `gh-pages`: static academic project page + PDF.
