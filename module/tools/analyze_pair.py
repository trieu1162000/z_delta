#!/usr/bin/env python3
"""Template-delta check: target app dump vs zygote64 dump.

Estimates a store that keeps target pages as LZ4(page XOR template), where a
template is either the zygote page at the same virtual address or a globally
similar zygote page.  Exact matches are reported separately because they are
likely already COW-shared and cost no physical page in the target process;
counting them as a saving would overstate the mechanism.
"""
import argparse
import ctypes
import hashlib
import json
import struct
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
    if magic.rstrip(b"\0") != b"PSNP1" or version != 1 or page_size != PAGE:
        raise SystemExit(f"{path}: bad dump")
    recs = []
    off = HDR.size
    for _ in range(pages):
        addr, vma_start, lz4_size, flags = REC.unpack_from(raw, off)
        off += REC.size
        data = raw[off:off + PAGE]
        off += PAGE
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
        return PAGE if n <= 0 or n >= PAGE else n


class Zstd:
    def __init__(self):
        self.lib = ctypes.CDLL("libzstd.so.1")
        self.lib.ZSTD_compressBound.argtypes = [ctypes.c_size_t]
        self.lib.ZSTD_compressBound.restype = ctypes.c_size_t
        self.lib.ZSTD_compress.argtypes = [
            ctypes.c_char_p, ctypes.c_size_t, ctypes.c_char_p,
            ctypes.c_size_t, ctypes.c_int
        ]
        self.lib.ZSTD_compress.restype = ctypes.c_size_t
        self.bound = self.lib.ZSTD_compressBound(PAGE)
        self.dst = ctypes.create_string_buffer(self.bound)

    def compress(self, data):
        n = self.lib.ZSTD_compress(self.dst, self.bound, data, PAGE, 3)
        return PAGE if n >= PAGE else n


def csize(lz4, data):
    return META if not any(data) else lz4.compress(data) + META


def csize_z(zstd, data):
    return META if not any(data) else zstd.compress(data) + META


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("base")
    ap.add_argument("target")
    ap.add_argument("--topk", type=int, default=8)
    ap.add_argument("--templates-out")
    args = ap.parse_args()
    _, base = load_dump(args.base)
    _, target = load_dump(args.target)
    lz4 = LZ4()
    zstd = Zstd()

    base_addr = {r[0]: r for r in base}
    base_idx = {r[0]: i for i, r in enumerate(base)}
    idx = defaultdict(list)
    for i, (_, _, _, _, data) in enumerate(base):
        for c in range(NCHUNK):
            h = hashlib.blake2b(data[c * CHUNK:(c + 1) * CHUNK],
                                digest_size=8).digest()
            if len(idx[h]) < 64:
                idx[h].append(i)

    zram = 0
    delta_all = 0
    zram_diff = 0
    zram_diff_z = 0
    same_diff = 0
    glob_diff = 0
    best_diff = 0
    same_diff_z = 0
    glob_diff_z = 0
    best_diff_z = 0
    n_same_va = n_exact = n_diff = 0
    n_same_win = n_glob_win = n_best_win = 0
    exact_bytes = 0
    tmpl_counts = defaultdict(int)
    best_tmpl = None

    for addr, _vma, _lz4, _flags, data in target:
        z = csize(lz4, data)
        zz = csize_z(zstd, data)
        zram += z
        d_same = z
        d_glob = z
        d_same_z = zz
        d_glob_z = zz
        exact = False
        best_tid = None
        # same-VA template
        b = base_addr.get(addr)
        if b is not None:
            n_same_va += 1
            if data == b[4]:
                exact = True
            else:
                x = bytes(a ^ c for a, c in zip(data, b[4]))
                dz = lz4.compress(x) + META
                if dz < d_same:
                    d_same = dz
                    best_tid = base_idx[addr]
                dz = zstd.compress(x) + META
                if dz < d_same_z:
                    d_same_z = dz
        # global similar zygote candidates (content-addressed, no VA needed)
        cand = defaultdict(int)
        for c in range(NCHUNK):
            h = hashlib.blake2b(data[c * CHUNK:(c + 1) * CHUNK],
                                digest_size=8).digest()
            lst = idx.get(h)
            if lst and len(lst) <= 64:
                for j in lst:
                    cand[j] += 1
        for j, _s in sorted(cand.items(), key=lambda kv: -kv[1])[:args.topk]:
            bd = base[j][4]
            if data == bd:
                exact = True
                continue
            x = bytes(a ^ c for a, c in zip(data, bd))
            dz = lz4.compress(x) + META
            if dz < d_glob:
                d_glob = dz
                best_tid = j
            dz = zstd.compress(x) + META
            if dz < d_glob_z:
                d_glob_z = dz
        if exact:
            n_exact += 1
            exact_bytes += z
            delta_all += EXACT
            continue
        n_diff += 1
        zram_diff += z
        zram_diff_z += zz
        same_diff += d_same
        glob_diff += d_glob
        same_diff_z += d_same_z
        glob_diff_z += d_glob_z
        best = min(d_same, d_glob)
        best_z = min(d_same_z, d_glob_z)
        best_diff += best
        best_diff_z += best_z
        delta_all += best
        if d_same < z:
            n_same_win += 1
        if d_glob < z:
            n_glob_win += 1
        if best < z:
            n_best_win += 1
            if best_tid is not None:
                tmpl_counts[best_tid] += 1

    print(f"base={args.base} target={args.target}")
    print(f"target_pages={len(target)} base_pages={len(base)} "
          f"same_va={n_same_va} exact={n_exact} differing={n_diff} "
          f"same_wins={n_same_win} global_wins={n_glob_win} "
          f"best_wins={n_best_win}")
    print(f"zram_all={zram} delta_all={delta_all} "
          f"ratio_all={delta_all / zram:.4f} "
          f"saving_all={(1 - delta_all / zram) * 100:.2f}%")
    if zram_diff:
        print(f"zram_diff={zram_diff}")
        for name, val in (("same_va", same_diff), ("global", glob_diff),
                          ("best", best_diff)):
            print(f"{name}_diff={val} ratio={val / zram_diff:.4f} "
                  f"saving={(1 - val / zram_diff) * 100:.2f}%")
        print(f"zram_diff_zstd={zram_diff_z}")
        for name, val in (("same_va", same_diff_z), ("global", glob_diff_z),
                          ("best", best_diff_z)):
            print(f"{name}_diff_zstd={val} ratio={val / zram_diff_z:.4f} "
                  f"saving={(1 - val / zram_diff_z) * 100:.2f}%")
    print(f"exact_zram_bytes={exact_bytes} "
          f"exact_share={exact_bytes / zram * 100:.2f}%")
    if tmpl_counts:
        top = sum(sorted(tmpl_counts.values(), reverse=True)[:10])
        print(f"templates_used={len(tmpl_counts)} "
              f"template_bytes={len(tmpl_counts) * PAGE} "
              f"top10_share={top / sum(tmpl_counts.values()) * 100:.1f}%")
        if args.templates_out:
            with open(args.templates_out, "w") as f:
                json.dump({str(k): v for k, v in tmpl_counts.items()}, f)


if __name__ == "__main__":
    main()
