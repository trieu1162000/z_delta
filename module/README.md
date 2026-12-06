# module/

Public prototype code for z_delta.

- `src/zdelta_store/` — kernel template table + compressed page store.
- `prototype/` — userspace in/out store and content-search benchmark.
- `tools/` — page sampler, analyzers, build/run helpers.

Not a full zram replacement.  The COW-provenance classifier and swap/zram
hook are not implemented.
