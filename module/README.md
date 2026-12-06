# module/

Prototype code and measurement tools for `z_delta`.

- `src/zdelta_store/`: kernel template table and compressed page/delta store.
- `prototype/`: userspace in/out store and content-search benchmark.
- `tools/`: page sampler, analyzers, build and run helpers.

COW-provenance classification and swap/zram hooks remain future work. See
`../README.md`, `../ARTIFACT.md`, and `../docs/method.md`.
