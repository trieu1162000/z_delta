# module/

Public prototype code for z_delta.

- `src/zdelta_store/` — kernel template-table and compressed page store.
- `prototype/` — userspace in/out store and content-search benchmark.
- `tools/` — page sampler, analyzers, and build/run helpers.

This is not a full zram replacement.  The COW-provenance classifier and the
swap/zram hook are not implemented.  See `paper-m/paper-m.tex` and the
project site.
