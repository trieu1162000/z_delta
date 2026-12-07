# Method

**One sentence:** for an app-private COW page that differs from its zygote
template at the same virtual address, store `Zstd(P XOR T)` instead of
`Zstd(P)`; otherwise fall back to the normal compressed page.

This is not a new compression algorithm.  It is a per-page representation
choice plus a small live-template table.

## Template pool

- Build a table from stable `zygote64` pages, keyed by virtual address.
- Do not copy templates: reference the live shared zygote page.
- A missing, evicted, or stale template invalidates the delta path for that
  page; the normal compressed page remains valid.
- Build the table at runtime; template addresses are not stable across boots.

## Eligibility

```text
P == T        -> exact COW-shared page; do not store it
P != T        -> candidate for template delta
no T / bad T  -> store Zstd(P) (normal page fallback)
```

Only same-VA pages are candidates.  Content-only template search is not used;
it was measured and rejected because it was worse than same-VA and cost more
CPU.

## Encode and decode

```text
D       = P XOR T
S_page  = Zstd(P)
S_delta = Zstd(D)

if S_delta + metadata < S_page + metadata:
    store (DELTA, template_id, S_delta)
else:
    store (PAGE, S_page)
```

Restore is one decompression plus one XOR for deltas, followed by a hash
check.  Exact pages are excluded from both numerator and denominator because
they are already shared, not duplicated.

## Prototype status

The userspace in/out store and a controlled 128 MiB swap-path comparison
exist.  The comparison uses a 16 MiB synthetic template; at 16 children the
store is 77.40% smaller than zram Zstd, and the 8 MiB raw template pin makes
the charged footprint equal to the baseline.
The eight-application result remains a userspace compressed-store
measurement; interactive applications, a capacity sweep, and ARM64 hardware
are not included.

## Relation to prior work

Template-relative delta and similar-page deduplication are prior art
(AgentZip, Sparrow); zram already performs per-page Zstd compression.  This
work contributes a live same-VA template-table design, a kernel store
prototype, and the measurement that generic/content-only dedup is
insufficient after zram.
