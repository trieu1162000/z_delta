# Portable loadable module

`module/lkm/` implements z_delta as a zero-patch companion swap device for
Linux 6.18. It observes fork lineage through scheduler tracepoints, captures
template candidates with a kprobe on `try_to_unmap_one()`, and exposes
`/dev/zdelta0`. The module is an alternative to the in-tree zram extension: it
trades native zram writeback and sysfs controls for deployment on unmodified
kernels.

## Build and load

```sh
make -C /path/to/kernel/build M=$PWD/module/lkm modules
insmod module/lkm/z_delta.ko
dev=$(cat /sys/block/zdelta0/dev)
mknod /dev/zdelta0 b ${dev%:*} ${dev#*:}
mkswap /dev/zdelta0
swapon -p 100 /dev/zdelta0
```

Build against the target kernel's `Module.symvers`. The tested target is
Linux 6.18.33-cf618+ on Cuttlefish; the same source compiles against a host
6.18.54 tree. Module signing on locked Android devices requires the in-tree
path or a signed module.

`auto_track=1` is the default and tracks whole-system lineage. The optional
`echo <pid> > /sys/kernel/zdelta/register_root` interface pins one provider
before it forks. `cache_pages=256` is the default (1 MiB); the cache size and
disk capacity are module parameters.

## Design

### Lineage and root lifetime

- `sched_process_fork` creates or inherits a root epoch; `sched_process_exit`
  removes entries; `sched_process_exec` prunes the replaced child entry.
- The root table has 64 slots. When all slots are occupied, `zd_root_alloc()`
  selects an inactive auto root with zero live children, preferring the oldest
  32-bit epoch. The new mm is installed under `zd_root_lock`; after the lock
  is released, the old mm/root/epoch entry is removed by
  `zd_mm_remove_exact()` and the old mm reference is dropped.
- `zd_root_retire(root, epoch)` retires only the matching epoch, so a recycled
  root cannot be retired by a stale entry.
- `roots_recycled` counts the recycle path.

### Template capture and storage

- The kprobe extracts folio, VMA, and address during anonymous reverse
  mapping. A tracked process deposits a folio/VA hint. A root that is still
  shared with its children is accepted; a child hint does not overwrite the
  root hint.
- A template is compressed once into a private zsmalloc object. The read path
  maps the compressed object or an uncompressed cache page.
- `cache_pins` tracks active cache mappings. LRU eviction takes only entries
  with no pins, and a cache hit moves the entry to the recent end.
- Template references are held by `EXACT`/`DELTA` slots and by transient
  lookup/load paths. At reference zero, the template hash entry, zsmalloc
  object, cache page, and struct slot are reclaimed. The struct slot returns
  to a free list rather than extending the template array.
- `.swap_slot_free_notify` clears a freed swap slot and releases its template
  reference.

### Encoding

The userspace proxy evaluates the exact `min(Zstd(P XOR T), Zstd(P))` choice.
The module avoids compressing both candidates:

1. Sample 64 words at 64-byte strides.
2. If at least 55% of sampled words match, compress `P XOR T` once and store a
   delta if it beats the page limit.
3. Otherwise compress `P` through the normal path.
4. If `P == T`, store an exact template reference.
5. If compressed output reaches one page, store a raw page.

This prefilter explains the proxy-to-module boundary at 2 KiB mutation in
`content_similarity_proxy_zstd.csv`: the content proxy reports 1.76× VA
compression versus 3.12× similarity compression at 2 KiB, while the module's
55% prefilter rejects the candidate.

## Metadata layout

| Component | Size |
|---|---:|
| `struct zd_slot` | 16 B/slot |
| `struct zd_tmpl` | 72 B/template |
| Per-slot lock | 4 B/slot |
| Verify hash | 8 B/slot when enabled |
| Fallback zram slot metadata | 8 B/slot |
| Default cache | 256 pages (1 MiB) |

For a 512 MiB disk and `verify=1`, the reported metadata envelope is 7.75 MiB:
2.00 MiB slots, 2.25 MiB template records, 0.50 MiB locks, 1.00 MiB verify
hashes, 1.00 MiB fallback zram slots, and 1.00 MiB cache. With `verify=0`,
`verify_meta_bytes` is zero.

## Counters

`/sys/kernel/zdelta/stat` reports payload, cache, template, verifier, root,
and execution counters:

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

`verify_meta_bytes` is 1,048,576 B for 512 MiB with `verify=1`, and 0 for
`verify=0`. `slot_meta_bytes` retains its existing CSV-compatible formula.

## Five-repetition result

The full per-cell table, including quartiles, is in
`results/reps5-proto/summary_reps5.csv`. Medians:

| Workload | Configuration | zram-zstd (MiB) | z_delta (MiB) | Charged |
|---|---:|---:|---:|---:|
| CPython pre-fork | N=4, 50% | 45.85 | 43.07 | +6.07% |
| CPython pre-fork | N=4, 75% | 21.92 | 28.79 | −31.66% |
| CPython pre-fork | N=8, 50% | 65.45 | 43.87 | +32.55% |
| CPython pre-fork | N=8, 75% | 37.21 | 42.16 | −14.03% |
| Redis snapshot | 5% | 55.75 | 59.89 | −7.38% |
| Redis snapshot | 20% | 63.41 | 60.08 | +5.03% |
| Redis snapshot | 50% | 65.14 | 60.10 | +7.77% |

The module loses at the 75% CPython cells and Redis 5%, where fixed metadata
and template/cache cost dominate. The delta share is 99.36–99.91% for the
CPython cells and 99.55–99.67% for Redis.

## Scope

- The kprobe requires a stable, non-inlined `try_to_unmap_one()`.
- The block device does not implement zram writeback, multiple compressors, or
  zram sysfs controls.
- The cache and fixed metadata make low-fan-out and high-template-cost cases
  lossy; the CSV reports them without clipping.
- The measured Cuttlefish guest lacks the zstd CLI and KSM, so dictionary and
  KSM arms are not part of the five-repetition matrix.
- Bare-metal CloudLab x86_64 and Raspberry Pi 4 runs are not included yet.
