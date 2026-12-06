#!/usr/bin/env python3
"""Net template-delta model from analyze_pair outputs + template sets.

Reads build/pair_*.txt and build/tmpl_*.json, computes the union of zygote
template pages used by the apps, and charges the template pool at raw,
LZ4, and zstd cost (analytical accounting model over captured dumps).
"""
import glob
import json
import re
import sys

sys.path.insert(0, "module/tools")
from analyze_pair import LZ4, Zstd, META, load_dump  # noqa: E402


def one(path):
    txt = open(path).read()
    z = int(re.search(r"zram_diff_zstd=(\d+)", txt).group(1))
    d = int(re.search(r"best_diff_zstd=(\d+)", txt).group(1))
    return z, d


def main():
    pairs = sorted(glob.glob("build/pair_*.txt"))
    tmpls = sorted(glob.glob("build/tmpl_*.json"))
    if not pairs or not tmpls:
        raise SystemExit("missing build/pair_*.txt or build/tmpl_*.json")
    ztot = dtot = 0
    for p in pairs:
        z, d = one(p)
        ztot += z
        dtot += d
        print(f"{p}: zram_zstd={z} delta_zstd={d} "
              f"gross={(1 - d / z) * 100:.2f}%")
    union = set()
    for t in tmpls:
        union.update(json.load(open(t)).keys())
    _, base = load_dump("module/workloads/data/dumps/zygote.bin")
    lz4 = LZ4()
    zstd = Zstd()
    raw = lz4_cost = zstd_cost = 0
    for k in union:
        data = base[int(k)][4]
        raw += 4096
        lz4_cost += lz4.compress(data) + META
        zstd_cost += zstd.compress(data) + META
    print(f"apps={len(pairs)} templates_union={len(union)}")
    print(f"zram_zstd_total={ztot} delta_zstd_total={dtot} "
          f"gross_saving={(1 - dtot / ztot) * 100:.2f}%")
    print(f"template_raw={raw} lz4={lz4_cost} zstd={zstd_cost}")
    for name, cost in (("resident", 0), ("lz4", lz4_cost),
                       ("zstd", zstd_cost)):
        net = ztot - dtot - cost
        print(f"net_{name}={net} net_pct={net / ztot * 100:.2f}% "
              f"delta_plus_template={(dtot + cost) / ztot * 100:.2f}%")


if __name__ == "__main__":
    main()
