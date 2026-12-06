# tools

Public page-sampling, analysis, and build helpers used by the z_delta
prototype.

- `page_snapshot.c` samples resident anonymous pages.
- `analyze_pair.py` compares app pages with same-VA zygote templates.
- `analyze_dump.py` is the generic app-only similarity baseline.
- `page_residency.c` checks template residency.
- `zdelta_store_user.c` drives the kernel store test.

Raw dumps and internal measurement notes are not published.
