# Kernel swap-path evaluation

This note describes the controlled kernel experiment that accompanies the
userspace store in this repository.  The public snapshot includes the
workload, the raw counters, and the protocol; the in-tree kernel patch is not
included.

## Design

z_delta adds a template-relative path to zram:

- The anonymous rmap walk records the page-aligned virtual address of an
  order-0, exclusively mapped, private anonymous folio while the VMA is still
  available.
- The zram write path consumes the hint and resolves the address in a
  per-boot zygote template registry keyed by `(epoch, va)`.
- The registry takes a GUP reference to the zygote page and treats it as an
  immutable snapshot.  The prototype does not write-protect the page; a
  production design must write-protect or copy it.
- Identical pages become exact references.  Similar pages are encoded as a
  Zstd XOR delta in the same zsmalloc pool as zram.  A strided word prefilter
  skips pages whose match ratio is too low.
- A four-byte side array per slot stores the template id, the epoch, and two
  flag bits.  The device exposes the counters through
  `/sys/block/zram0/zdelta_stat`.

## Platform

The evaluation runs on Android 17 Cuttlefish with Linux 6.18.33 on x86_64.
The guest exposes a 128 MiB zram0 device and the z_delta sysfs interface.

## Workload

`module/workloads/zdtest.c` maps a 16 MiB private anonymous region, fills it
with a deterministic byte pattern, and registers the parent as the template
epoch.  Each child writes one byte in every page of the first 8 MiB, breaking
COW, and calls `MADV_PAGEOUT`.  The parent waits until every child has
stored its pages, the host samples `mm_stat` and `zdelta_stat` while the
pages are held in the compressed store, and the children then read the pages
back and verify them.

`module/workloads/run_swap_comparison.sh` runs the matrix: 4, 8, 12, and 16
children, two configurations (zram Zstd and z_delta), five interleaved
repetitions, 128 MiB zram0, Zstd.

## Results

At 16 children the zram Zstd configuration holds 9.37 MiB including its
side array.  The z_delta store is 1.34 MiB: 0.59 MiB payload, 0.43 MiB
zsmalloc size-class overhead, and 0.32 MiB metadata.  That is an 85.7%
meta-inclusive reduction (93.0% payload-only).  The 8 MiB raw template pin
raises the charged footprint to 9.34 MiB, slightly below the baseline at
this scale.

| Children | zram Zstd (MiB) | z_delta store (MiB) | Store saving | Pinned (MiB) | Charged overhead |
|---:|---:|---:|---:|---:|---:|
| 4 | 2.61 | 0.59 | 77.4% | 8.00 | 229.1% |
| 8 | 4.86 | 0.84 | 82.7% | 8.00 | 81.9% |
| 12 | 7.12 | 1.09 | 84.7% | 8.00 | 27.7% |
| 16 | 9.37 | 1.34 | 85.7% | 8.00 | -0.3% |

Every cell reports `bad=0` and `verify_mismatch_count=0`; the raw counters
are in [`results/kernel_comparison.csv`](../results/kernel_comparison.csv).

## Accounting and limits

The 85.7% figure is meta-inclusive: the baseline is zram `mem_used_total`
plus the same 0.32 MiB side array, and the store is the z_delta
`mem_used_total` plus that array.  The compressed-payload ratio is 93.0%.  The
verifier's 8 B/slot array adds 0.25 MiB at 32k slots; it is a debug-only
option and is excluded from the charged footprint above.  Including it
raises the 16-child charged footprint to 9.59 MiB, or 2.3% above the
baseline.

The workload is synthetic: each child changes one byte per page, so the
93.0% gross saving is a best-case bound, not the 57.28% same-VA result on
the eight-application population.  The 8 MiB raw template pin is the
conservative model; the userspace eight-application figure in the main
README charges a 1.00 MiB compressed template instead.  With a raw pin, that
userspace result would regress by 3.0%.

The charged footprint reaches parity only at 16 children.  At 15 children the
interpolated overhead is about 5.1%.  With the verifier disabled, per-page put
latency is 5.03 us versus 3.97 us for zram Zstd, and per-page get latency is
2.97 us versus 1.45 us; the template lookup and XOR dominate the read-side
gap.  The verifier adds a separate write-side hash and raises put to 7.16 us
and get to 3.50 us.  The experiment does not cover interactive
applications, a 96/128/192 MiB capacity sweep, real UFS writeback, or ARM64
hardware.
