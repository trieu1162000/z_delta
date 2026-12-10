# z_delta portable loadable module

`z_delta.ko` is a zero-patch companion swap device for Linux 6.18. It observes
fork lineage through scheduler tracepoints, captures swap-out addresses with a
kprobe on `try_to_unmap_one()`, and stores normal, exact, or XOR-delta objects
behind `/dev/zdelta0`. The module source is tied to the staging kernel at
`6.18.33-cf618+`; it also compiles against a host `6.18.54` tree.

## Build

```sh
make -C /path/to/kernel/build M=$PWD/module/lkm modules
```

Build against the target kernel's `Module.symvers`. The module is
source-portable, not binary-portable; rebuild it for each target kernel and
symbol table.

## Runtime

`auto_track=1` is the default and tracks whole-system fork lineage. The
optional `/sys/kernel/zdelta/register_root` interface remains available when a
specific provider must be pinned before it forks.

```sh
insmod module/lkm/z_delta.ko
dev=$(cat /sys/block/zdelta0/dev)
mknod /dev/zdelta0 b ${dev%:*} ${dev#*:}
mkswap /dev/zdelta0
swapon -p 100 /dev/zdelta0
```

The default cache is 256 pages (1 MiB). Disks and cache sizes are module
parameters. The clean reset path is `swapoff`, `rmmod z_delta`, then `insmod`.

## Design summary

- **Lineage.** Scheduler fork/exit tracepoints maintain an RCU hash of roots
  and descendants. `sched_process_exec` prunes child entries so `fork+exec`
  does not retain stale lineage.
- **Root reuse.** Roots carry a 32-bit epoch. When all 64 root slots are in
  use, an inactive auto root with no live children is recycled; the old
  mm/root/epoch entry is removed exactly before the old mm reference is
  dropped. `roots_recycled` counts this path.
- **Provenance and capture.** A kprobe on the anonymous rmap callback deposits
  a folio/VA hint. A root page may still be shared with children; the capture
  path accepts the active root page and preserves the root hint against child
  overwrite.
- **Templates.** A template is compressed once into the private zsmalloc pool.
  A bounded uncompressed cache is managed by `cache_pins`; eviction takes only
  unpinned entries. Template references are refcounted, and unreferenced
  templates return their compressed object, cache page, and struct slot to a
  free list.
- **Encoding.** The first 64-word strided sample estimates similarity. A match
  ratio of at least 55% selects one Zstd compression of `P XOR T`; otherwise
  the normal page is compressed. Exact pages reference the template without a
  payload. A raw fallback handles incompressible output.
- **Swap teardown.** `.swap_slot_free_notify` releases a slot and its template
  reference when the swap entry is freed.

## Layout and accounting

The 512 MiB configuration uses:

- `zd_slot`: 16 B
- `zd_tmpl`: 72 B
- slot locks: 4 B/slot
- verification hashes: 8 B/slot when `verify=1`
- fallback zram slot metadata: 8 B/slot
- default template cache: 256 pages (1 MiB)

`/sys/kernel/zdelta/stat` exports:

```text
orig_data_bytes, compr_data_bytes, mem_used_bytes
tmpl_cache_bytes, tmpl_count, tmpl_active, tmpl_compr_bytes
tmpl_cache_hits, tmpl_cache_misses
exact_pages, delta_pages, normal_pages, raw_pages
hints, put_ns_total, get_ns_total
verify_mismatch_count
auto_track, auto_promoted_roots, roots_recycled, exec_pruned
max_templates, template_meta_bytes, slot_meta_bytes, verify_meta_bytes
```

`verify_meta_bytes` is 1,048,576 B for a 512 MiB device with `verify=1`, and
zero with `verify=0`. `slot_meta_bytes` retains its existing accounting so the
benchmark CSV columns stay compatible.

## Five-repetition results

The five-repetition Cuttlefish run has three available arms; the guest lacks
the zstd CLI and KSM. Medians below are from `results/reps5-proto/`.

| Workload | Configuration | zram-zstd (MiB) | z_delta (MiB) | Charged |
|---|---:|---:|---:|---:|
| CPython pre-fork | N=4, 50% | 45.85 | 43.07 | +6.07% |
| CPython pre-fork | N=4, 75% | 21.92 | 28.79 | −31.66% |
| CPython pre-fork | N=8, 50% | 65.45 | 43.87 | +32.55% |
| CPython pre-fork | N=8, 75% | 37.21 | 42.16 | −14.03% |
| Redis snapshot | 5% | 55.75 | 59.89 | −7.38% |
| Redis snapshot | 20% | 63.41 | 60.08 | +5.03% |
| Redis snapshot | 50% | 65.14 | 60.10 | +7.77% |

The module loses at the 75% CPython cells and Redis 5%; the fixed metadata and
template cost dominate there. It wins at N=4/50%, N=8/50%, and Redis 20/50%.

## Scope and limits

- The kprobe requires `try_to_unmap_one()` to remain symbol-resolvable and
  non-inlined. A kernel rename or inline disables provenance and falls back to
  normal storage.
- The block device has no zram writeback, multi-compressor, or zram sysfs
  controls. Use the in-tree path when those matter.
- Module signing blocks locked Android devices.
- Measurements are from a four-vCPU Cuttlefish VM. Guardrail single-process
  latency has VM jitter; CloudLab x86_64 and Raspberry Pi 4 bare-metal runs
  remain to be collected.
