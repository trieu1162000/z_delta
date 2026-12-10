# Method

z_delta tests a same-virtual-address template before a page enters compressed
swap. The design has a userspace proxy model and a loadable-kernel path. They
share the template concept but make different compression decisions.

## Userspace proxy model

For a private COW page `P` and a same-VA template `T`, the proxy computes:

```text
D       = P XOR T
S_page  = Zstd(P)
S_delta = Zstd(D)
store   = min(S_page, S_delta)
```

The proxy may compress both candidates to make this exact comparison. Exact
pages (`P == T`) are already COW-shared and are excluded from the non-exact
denominator. The proxy charges compressed template bytes separately and uses
16 B/page for store metadata. Content-similarity search is measured as a
separate candidate source; it is not part of the kernel policy.

## Loadable-module path

The module does not compress both candidates. A strided prefilter samples 64
words at 64-byte strides, one word per sample:

1. If `P == T`, store an exact template reference with no payload.
2. Compute the fraction of equal sampled words.
3. If the fraction is at least `theta_hi = 55%`, compress `P XOR T` once.
4. Otherwise compress `P` through the normal page path.
5. If Zstd output reaches one page, use the raw fallback.

The prefilter is a cheap admission test, not a similarity search. The measured
proxy boundary is visible at 2 KiB mutation: the host-zstd proxy reports
1.76× compression for VA deltas versus 3.12× for content-similarity candidates
in `content_similarity_proxy_zstd.csv`. The module's 55% sampled-word threshold
rejects that candidate class rather than paying for a second compression.

## Template table and lineage

The kernel path needs the originating virtual address while the page is still
in the reverse-mapping walk. z_delta obtains it from a kprobe on anonymous
`try_to_unmap_one()` and keys templates by `(root, epoch, VA)`.

- `auto_track=1` is the default. Scheduler tracepoints attach forked
  descendants to a root; an optional `register_root` write pins a provider.
- `sched_process_exec` prunes entries for the replaced process image.
- Templates capture from an active root even while the root folio remains
  shared with children. A child hint cannot overwrite a root hint for the
  same folio.
- A template is immutable. `EXACT` and `DELTA` slots hold references; lookups
  and reads take temporary references. At zero references, the template
  object, cache page, hash node, and struct slot are reclaimed.
- Slots are 16 B and templates are 72 B. The default cache is 256 pages
  (1 MiB). The module uses a free list for reclaimed template slots.
- Roots carry a 32-bit epoch. When the 64-slot root table is full, an inactive
  auto root with no live children is recycled. The exact mm/root/epoch entry
  is removed with the old mm reference after the root lock is released.

## Eligibility and fallback

```text
P == T                  -> exact template reference
P != T, match >= 55%    -> Zstd(P XOR T)
P != T, match < 55%     -> Zstd(P)
missing/stale template  -> Zstd(P)
```

A missing, reclaimed, or epoch-mismatched template invalidates the delta path
for that page only. Normal compressed storage remains valid. `.swap_slot_free_notify`
releases the slot and its template reference when the swap entry is freed.

## Relation to prior work

Template-relative encoding appears in AgentZip for agent sandboxes, while
Sparrow and Difference Engine use content similarity or fingerprints. z_delta
contributes a kernel placement that recovers same-VA lineage from the
reverse-mapping path, a portable probe-based realization, and a measured
charged-footprint boundary for fixed template and cache costs.
