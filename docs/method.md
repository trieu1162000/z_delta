# Method

For an app-private COW page `P` that differs from its zygote template `T` at
the same virtual address, `z_delta` stores `Zstd(P XOR T)` when smaller than
`Zstd(P)`, and otherwise stores `Zstd(P)`. The design pairs a per-page delta
selection rule with a live same-VA template table.

## Template pool

- Build the table at runtime from live `zygote64` pages keyed by virtual
  address (addresses are boot-local).
- Reference shared zygote pages directly without copying template bytes.
- Fall back to normal `Zstd(P)` compression whenever a template is missing,
  evicted, or stale.

## Eligibility

```text
P == T        -> exact COW-shared page; excluded from store
P != T        -> candidate for template delta
no T / bad T  -> store Zstd(P) (normal page fallback)
```

Only same-VA templates are queried. Content-only template search degraded
savings (4.44% top-1 and 6.85% top-4 vs. 8.59% same-VA) at higher CPU cost and
was rejected.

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

Restore runs one Zstd decompression followed by one XOR for delta entries and
a hash verification. Exact shared pages (`P == T`) are excluded from both
numerator and denominator.

## Relation to prior work

Template-relative delta encoding (AgentZip) and similar-page deduplication
(Sparrow) are established techniques, and `zram` performs per-page Zstd
compression. `z_delta` contributes a live same-VA template-table design, an
in-kernel store prototype, and empirical measurements showing that generic and
content-only deduplication yield small gains after `zram`.
