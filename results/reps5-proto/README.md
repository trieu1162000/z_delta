# REPS=5 proto measurements

This directory contains the five-repetition benchmark run for the z_delta
module source at commit `b5d6330` on Linux `6.18.33-cf618+`.

## Run configuration

- Profile: `proto`
- Repetitions: 5
- Host architecture: `x86_64`
- CPUs: 4
- Command: `REPS=5 sh internal/bench/linux_suite/run_all.sh --profile proto`
- Guest content-similarity proxy compressor: zlib
- Host content-similarity proxy compressor: zstd CLI 1.5.7

The guest did not provide the zstd CLI or KSM, so `zram-zstd-dict` and
`ksm+zram-zstd` are absent. The measured arms are `zram-lz4`, `zram-zstd`, and
`z_delta`.

## Files

- `cpython_prefork.csv`: 60 rows, five reps of four pre-fork configurations
  for three arms.
- `redis_bgsave.csv`: 45 rows, five reps of three mutation levels for three
  arms.
- `guardrail_real.csv`: 20 rows, five reps of single-process and fork/exec
  guardrails with the module unloaded and loaded.
- `lru_sensitivity.csv`: 15 rows, five reps of template cache sizes 256, 512,
  and 1024 pages.
- `content_similarity_proxy.csv`: guest proxy output using zlib.
- `content_similarity_proxy_zstd.csv`: host rerun using the zstd CLI.
- `env_meta.json`: guest environment metadata.
- `summary_reps5.csv`: per-case median, quartiles, IQR, and mean for the
  reported metrics.
- `SHA256SUMS`: checksums for the result files.
- `SOURCE_MANIFEST.txt`: source commit, source hash, module hash, and kernel.

## Integrity

All rows report zero `verify_mismatch`, zero `bad`, and zero `oom_kills`.
No result cell is empty or non-finite. The full run exited with status 0.
