# module/

Prototype code and measurement tools for `z_delta`.

- `src/zdelta_store/`: kernel template table and compressed page/delta store.
- `prototype/`: userspace in/out store and content-search benchmark.
- `tools/`: page sampler, analyzers, build and run helpers.

The in-tree patch adds COW-provenance classification and zram integration; this snapshot includes the controlled comparison workload, not the patch. See
`../README.md`, `../ARTIFACT.md`, and `../docs/method.md`.
