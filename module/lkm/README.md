# z_delta portable loadable module

`z_delta.ko` is a zero-patch companion swap device for Linux 6.18.  It
observes fork lineage through scheduler tracepoints, captures swap-out
virtual addresses with a kprobe on `try_to_unmap_one()`, snapshots template
pages into a private zsmalloc pool, and stores normal, exact, or XOR-delta
objects behind `/dev/zdelta0`.

## Build

```sh
make -C /path/to/kernel/build M=$PWD modules
```

For the staged Cuttlefish kernel:

```sh
make -C "$KDIR" M=$PWD/module/lkm modules
```

The module must be built against the target kernel's `Module.symvers`
(`vmlinux.symvers` for the locally built 6.18.33 tree).  The tested host
6.18.54 WSL tree also compiles the source.

## Runtime

```sh
insmod z_delta.ko
dev=$(cat /sys/block/zdelta0/dev)
mknod /dev/zdelta0 b ${dev%:*} 0
mkswap /dev/zdelta0
swapon -p 100 /dev/zdelta0
```

Register a template process before it forks:

```sh
echo <pid> > /sys/kernel/zdelta/register_root
```

Counters are in `/sys/kernel/zdelta/stat`:

- `orig_data_bytes`, `compr_data_bytes`, `mem_used_bytes`
- `tmpl_cache_bytes`, `tmpl_count`
- `exact_pages`, `delta_pages`, `normal_pages`, `raw_pages`
- `hints`, `put_ns_total`, `get_ns_total`
- `verify_mismatch_count`

The module reload is the clean reset path: `swapoff`, `rmmod z_delta`,
`insmod`.  The current prototype does not expose a sysfs reset.

## Workload

`module/workloads/zdtest.c` supports an optional `lkm` argument:

```sh
zdtest hold 8 16 50 1 register 10 lkm
```

It writes `/sys/kernel/zdelta/register_root` and swaps to `/dev/zdelta0`.
The optional final argument selects bytes changed per page (default 1).

## Scope and limits

- The kprobe requires `try_to_unmap_one()` to remain non-inlined and
  symbol-resolvable.  A kernel rename or inline disables provenance and
  falls back to normal storage.
- The module is source-portable, not binary-portable: rebuild per kernel;
  module signing blocks locked Android devices.
- The block device has no zram writeback, multi-compressor, or zram sysfs
  controls.  Use the in-tree patch when those matter.
- Each per-CPU Zstd workspace has its own mutex; slot metadata uses per-slot
  spinlocks.  A single 16-worker run after this change measured 35.4/7.9 us
  at the 2 MiB cache and 23.2/10.3 us at 4 MiB.
- No exact-reference page was produced by the controlled one-byte workload;
  the exact path is implemented but not exercised by that matrix.
