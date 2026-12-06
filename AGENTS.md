# Repository rules

This repository is a public research artifact. Treat every branch, commit
message, tag, file, comment, log, and release note as public and permanent.

## 1. Public-tree hygiene

Do not commit private manuscript drafts, venue targets, reviewer notes,
internal planning logs, AI/agent meta-commentary, or absolute local paths
(`/home/...`), hostnames, credentials, or personal emails.

## 2. Commit messages

Format:

```text
<subsystem>: <imperative summary>

<body: what changed and why, measurements, limitations>
```

Rules:

- Subject at most 72 characters, imperative, no trailing period.
- Body wrapped at 72 columns; explain the change, not the process.
- One logical change per commit.

## 3. Evidence and claims

- Keep raw CSV measurements and reproduction scripts in sync.
- Keep negative results (such as content-only template search) and scope
  boundaries (compressed-store footprint vs. swap-path physical RAM).
- Do not push, create, delete, or rewrite public remote branches without
  explicit user approval in the current turn.

## 4. Technical writing and figure standards

Apply these rules to all documentation, code comments, project pages, and
figures so the artifact reads like a concise systems paper rather than
generated filler:

### Prose hygiene

- **No significance inflation or marketing vocabulary.** Avoid `pivotal`,
  `groundbreaking`, `delve`, `tapestry`, `testament`, `landscape`, `realm`,
  `seamless`, `robust` (outside fault tolerance), `leverage`, `harness` (as a
  verb), `headline result`, `game-changer`, `unlock`, `noteworthy`, and
  `dramatically`. Quantify effects or name the mechanism instead.
- **No repetitive contrastive templates.** Avoid `"not X, but Y"`,
  `"not merely X, rather Y"`, or `"is a store, not a swap hook"`. State what
  the system implements and its boundary directly in affirmative clauses.
- **No em-dash overuse or mechanical rule-of-three padding.** Vary sentence
  length naturally and prefer periods, commas, colons, or parentheses over
  repeated `—` dashes.
- **No throat-clearing or participial slop.** Cut openings such as
  `"It is worth noting that"`, `"Furthermore,"`, and `"In summary,"`, and cut
  trailing `-ing` commentary such as `"...highlighting..."` or
  `"...underscoring..."`.
- **No repetitive disclaimer bullet dumps.** State operating regime,
  experimental envelope, and system assumptions once per document in cohesive
  technical prose instead of repeating caveats in every section.
- **Active, concrete engineering prose.** Name the kernel, allocator, or
  benchmark actor (`zram`, `zygote64`, `Zstd`, `zdelta_store`) and keep US
  technical English consistent throughout.

### Figure standards

- **Visual abstraction over text boxes.** Use boundaries, queues, page tiles,
  mini schematics, and aligned bars instead of multi-line prose inside boxes.
  Keep diagram node labels to 2–4 words and move narrative explanations to the
  caption.
- **Conceptual mechanisms in architecture diagrams.** Keep raw C macros,
  flags, and parameter tables out of diagrams; represent concepts
  (`Template Table`, `Size Gate`, `Hash Store`) and specify exact symbols in
  prose.
- **Compact plot titles.** Keep subplot titles to 2–4 words
  (`(a) Store Footprint`, `(b) Savings vs. Zstd`); place sample sizes,
  error-bar definitions, and experimental notes in the caption.
- **No floating prose callouts over plot axes.** Show comparisons visually or
  place context in the caption.
- **Mandatory 300-DPI visual inspection.** Render every figure to PNG via
  `./figures/render.sh` and inspect all panels for overlaps, clipping, text
  density, and exact numerical agreement before committing.
