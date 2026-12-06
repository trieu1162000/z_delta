# z_delta

**Zygote-template delta compression for Android compressed memory — prototype.**

- Project page: https://trieu1162000.github.io/z_delta/
- Paper source: `paper-m/paper-m.tex` (PDF: `paper-m/paper-m.pdf`)
- Method: `docs/method.md`
- Kernel store: `module/src/zdelta_store/`
- Userspace stores: `module/prototype/`

## Status

A store-level prototype, not a full zram replacement.  Net compressed-store
footprint is 9.57% below zram Zstd on the same page population; the kernel
store round-trips 6,000 pages with zero verification failures.  The
COW-provenance classifier and swap/zram hook are not implemented.

## Build

```sh
cd paper-m && make
bash module/tools/build_zdelta_store.sh
bash module/tools/build_zdelta_store_module.sh
```

Healthier inside a Linux kernel build tree; see the source headers.

## Branches

- `main` — public code, paper source, method.
- `gh-pages` — static project site only.
