#!/usr/bin/env python3
"""Validate the curated result CSVs and the headline numbers."""
from __future__ import annotations

import csv
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
REQ = {
    "zram_baseline.csv": {"algorithm", "compr_data_bytes", "mem_used_bytes", "pages"},
    "store_gate.csv": {"rep", "zram_zstd_bytes", "store_bytes", "template_bytes", "gross_pct", "net_pct", "bad"},
    "kernel_store.csv": {"templates", "pages", "delta_pages", "normal_pages", "stored_bytes", "bad"},
    "content_search.csv": {"arm", "bytes", "vs_page_pct"},
    "mmd_system.csv": {"app", "arm", "reps", "hot_p95_us", "cold_p95_us", "zram_after_kb", "bd_writes"},
}


def main() -> int:
    for name, cols in REQ.items():
        path = ROOT / "results" / name
        if not path.exists():
            print(f"missing {path}")
            return 1
        with path.open(newline="") as f:
            rows = list(csv.DictReader(f))
        missing = cols - set(rows[0].keys() if rows else ())
        if missing:
            print(f"{name}: missing columns {sorted(missing)}")
            return 1
        print(f"{name}: {len(rows)} rows")
    with (ROOT / "results" / "store_gate.csv").open(newline="") as f:
        r = list(csv.DictReader(f))
    for row in r:
        assert int(row["bad"]) == 0
        assert float(row["gross_pct"]) > 0
        assert float(row["net_pct"]) > 0
    print("headline checks: PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
