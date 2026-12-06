#!/usr/bin/env python3
"""Analyze page_snapshot binary dumps for Paper M headroom.

Estimates a Sparrow-style global similar-page delta store:

  zram-like   : sum LZ4(page)
  similar     : for each page, find previous pages sharing >=4 of 64
                content-defined 64B chunks; store LZ4(page XOR base) if
                smaller, else LZ4(page).  An exact duplicate costs 8B.

The estimate is deliberately generous to the delta store: metadata is only
16B/page, candidate search is free, and the best of several bases is used.
If it cannot beat zram by >=10%, the direction has no measured headroom.
"""
import argparse
import ctypes
import hashlib
import json
import struct
import sys
from collections import defaultdict

PAGE = 4096
CHUNK = 64
NCHUNK = PAGE // CHUNK
META = 16
EXACT = 8

HDR = struct.Struct("<8sIIII")
REC = struct.Struct("<QQII")


def load_dump(path):
    with open(path, "rb") as f:
        raw = f.read()
    magic, version, page_size, pid, pages = HDR.unpack_from(raw, 0)
    if magic.rstrip(b"\0") != b"PSNP1":
        raise SystemExit(f"{path}: bad magic {magic!r}")
    if version != 1 or page_size != PAGE:
        raise SystemExit(f"{path}: unsupported version/size")
    recs = []
    off = HDR.size
    for _ in range(pages):
        addr, vma_start, lz4_size, flags = REC.unpack_from(raw, off)
        off += REC.size
        data = raw[off:off + PAGE]
        off += PAGE
        if len(data) != PAGE:
            raise SystemExit(f"{path}: truncated page")
        recs.append((addr, vma_start, lz4_size, flags, data))
    return pid, recs


class LZ4:
    def __init__(self):
        self.lib = ctypes.CDLL("liblz4.so.1")
        self.lib.LZ4_compressBound.argtypes = [ctypes.c_int]
        self.lib.LZ4_compressBound.restype = ctypes.c_int
        self.lib.LZ4_compress_default.argtypes = [
            ctypes.c_char_p, ctypes.c_char_p, ctypes.c_int, ctypes.c_int
        ]
        self.lib.LZ4_compress_default.restype = ctypes.c_int
        self.bound = self.lib.LZ4_compressBound(PAGE)
        self.dst = ctypes.create_string_buffer(self.bound)

    def compress(self, data):
        n = self.lib.LZ4_compress_default(data, self.dst, PAGE, self.bound)
        if n <= 0 or n >= PAGE:
            return PAGE
        return n


def analyze(path, topk=8, min_shared=4):
    pid, recs = load_dump(path)
    lz4 = LZ4()
    zram = 0
    lz4_sizes = []
    for _, _, _lz4, _, data in recs:
        n = lz4.compress(data)
        lz4_sizes.append(n)
        zram += (EXACT if not any(data) else n + META)
    # zram zero-page handling: zero page costs only metadata.
    zram = sum((META if not any(r[4]) else lz4_sizes[i] + META)
               for i, r in enumerate(recs))

    index = defaultdict(list)
    exact_seen = {}
    total_delta = 0
    n_exact = 0
    n_delta = 0
    n_candidates = 0
    best_delta_sizes = []

    for i, (addr, vma, _lz4, _flags, data) in enumerate(recs):
        full = hashlib.blake2b(data, digest_size=8).digest()
        if full in exact_seen:
            total_delta += EXACT
            n_exact += 1
            best_delta_sizes.append(EXACT)
            # still index this page for later candidates
        else:
            cand = defaultdict(int)
            for c in range(NCHUNK):
                h = hashlib.blake2b(data[c * CHUNK:(c + 1) * CHUNK],
                                    digest_size=8).digest()
                lst = index.get(h)
                if lst and len(lst) <= 64:
                    for j in lst:
                        cand[j] += 1
            ranked = sorted(cand.items(), key=lambda kv: -kv[1])[:topk]
            ranked = [(j, s) for j, s in ranked if s >= min_shared]
            n_candidates += len(ranked)
            best = lz4_sizes[i] + META
            for j, _s in ranked:
                base = recs[j][4]
                if data == base:
                    best = min(best, EXACT)
                    continue
                x = bytes(a ^ b for a, b in zip(data, base))
                d = lz4.compress(x) + META
                if d < best:
                    best = d
            if best < lz4_sizes[i] + META:
                n_delta += 1
            total_delta += best
            best_delta_sizes.append(best)
            exact_seen[full] = i
        for c in range(NCHUNK):
            h = hashlib.blake2b(data[c * CHUNK:(c + 1) * CHUNK],
                                digest_size=8).digest()
            lst = index[h]
            if len(lst) < 64:
                lst.append(i)

    sim_ratio = total_delta / zram if zram else 1.0
    out = {
        "file": path,
        "pid": pid,
        "pages": len(recs),
        "zram_lz4_bytes": zram,
        "similar_delta_bytes": total_delta,
        "similar_ratio": round(sim_ratio, 4),
        "saving_vs_zram": round(1.0 - sim_ratio, 4),
        "exact_dups": n_exact,
        "delta_wins": n_delta,
        "avg_candidates": round(n_candidates / len(recs), 2),
    }
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("dumps", nargs="+")
    ap.add_argument("--json", action="store_true")
    ap.add_argument("--topk", type=int, default=8)
    ap.add_argument("--min-shared", type=int, default=4)
    args = ap.parse_args()
    results = [analyze(p, topk=args.topk, min_shared=args.min_shared)
               for p in args.dumps]
    if args.json:
        print(json.dumps(results, indent=2))
    else:
        for r in results:
            print(f"{r['file']}: pages={r['pages']} zram={r['zram_lz4_bytes']} "
                  f"similar={r['similar_delta_bytes']} "
                  f"ratio={r['similar_ratio']:.4f} "
                  f"saving={r['saving_vs_zram']*100:.2f}% "
                  f"exact={r['exact_dups']} delta_wins={r['delta_wins']} "
                  f"avg_cand={r['avg_candidates']}")


if __name__ == "__main__":
    main()
