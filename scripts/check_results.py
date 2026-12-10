#!/usr/bin/env python3
"""Validate curated result CSVs and the Stage A five-repetition snapshot."""
from __future__ import annotations

import csv
import math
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

REPS5 = {
    "cpython_prefork.csv": 60,
    "redis_bgsave.csv": 45,
    "guardrail_real.csv": 20,
    "lru_sensitivity.csv": 15,
    "content_similarity_proxy.csv": 4,
    "content_similarity_proxy_zstd.csv": 4,
}

INTEGRITY = ("verify_mismatch", "bad", "oom_kills")
MAIN_COLUMNS = {
    "env", "guardrail_case", "arm", "rep", "workers", "mem_ratio_pct",
    "mutation_pct", "lkm_loaded", "orig_bytes", "zsmalloc_mem_bytes",
    "total_dram_bytes", "effective_ratio", "charged_saving_pct",
    "delta_share_pct", "throughput_ops_s", "p99_ms", "put_us", "get_us",
    "bad", "verify_mismatch", "oom_kills",
}
PROXY_COLUMNS = {
    "mutation_bytes", "workers", "compressor", "orig_pages", "exact_hits",
    "sim_delta_hits", "va_delta_hits", "scan_cpu_ms", "va_cpu_ms",
    "sim_ratio", "va_ratio",
}


def fail(name: str, message: str) -> int:
    print(f"{name}: {message}")
    return 1


def finite_nonempty(row: dict[str, str], name: str, line: int) -> bool:
    for key, value in row.items():
        text = (value or "").strip()
        if not text:
            print(f"{name}:{line}: empty {key}")
            return False
        if text.lower() in {"nan", "+nan", "-nan", "inf", "+inf", "-inf"}:
            print(f"{name}:{line}: non-finite {key}={text}")
            return False
        try:
            number = float(text)
        except ValueError:
            continue
        if not math.isfinite(number):
            print(f"{name}:{line}: non-finite {key}={text}")
            return False
    return True


def check_reps5() -> int:
    base = ROOT / "results" / "reps5-proto"
    for name, expected_rows in REPS5.items():
        path = base / name
        if not path.exists():
            return fail(name, f"missing {path}")
        with path.open(newline="") as f:
            reader = csv.DictReader(f)
            rows = list(reader)
            fields = set(reader.fieldnames or ())
        if len(rows) != expected_rows:
            return fail(name, f"expected {expected_rows} rows, got {len(rows)}")
        required = PROXY_COLUMNS if name.startswith("content_similarity_proxy") else MAIN_COLUMNS
        missing = required - fields
        if missing:
            return fail(name, f"missing columns {sorted(missing)}")
        if not name.startswith("content_similarity_proxy"):
            reps = {row["rep"] for row in rows}
            if reps != {str(i) for i in range(1, 6)}:
                return fail(name, f"expected reps 1..5, got {sorted(reps)}")
            for line, row in enumerate(rows, 2):
                for key in INTEGRITY:
                    if row[key] not in {"0", "0.0"}:
                        return fail(name, f"line {line} has {key}={row[key]}")
        for line, row in enumerate(rows, 2):
            if not finite_nonempty(row, name, line):
                return 1
        print(f"{name}: {len(rows)} rows")
    print("REPS=5 checks: PASS")
    return 0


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
        rows = list(csv.DictReader(f))
    for row in rows:
        assert int(row["bad"]) == 0
        assert float(row["gross_pct"]) > 0
        assert float(row["net_pct"]) > 0
    print("summary checks: PASS")
    return check_reps5()


if __name__ == "__main__":
    sys.exit(main())
