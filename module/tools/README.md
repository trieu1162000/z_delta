# tools

Public helpers for the z_delta prototype.

- `page_snapshot.c` — samples resident anonymous pages; ARM64 build included.
- `analyze_pair.py` — same-VA template vs page comparison.
- `analyze_dump.py` — generic app-only similarity baseline.
- `page_residency.c` — template residency probe.
- `zdelta_store_user.c` — drives the kernel store test.
- build/run scripts for the userspace and kernel prototypes.

Raw dumps and internal measurement notes are not published.  See `ARTIFACT.md`.
