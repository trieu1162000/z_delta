# module/

Public prototype code for z_delta.

- `src/zdelta_store/` — kernel template table + compressed page/delta store.
  A store prototype, not a swap hook.
- `prototype/` — userspace in/out store and content-search benchmark.
- `tools/` — page sampler, analyzers, build/run helpers.

The COW-provenance classifier and swap/zram integration are future work.
See the repository `README.md`, `ARTIFACT.md`, and `docs/method.md`.
