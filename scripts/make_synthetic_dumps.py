#!/usr/bin/env python3
"""Generate a tiny PSNP1 base/app dump pair for the z_delta quickstart."""
from __future__ import annotations

import argparse
import random
import struct
from pathlib import Path

PAGE = 4096
HDR = struct.Struct("<8sIIII")
REC = struct.Struct("<QQII")


def write_dump(path: Path, pages: list[tuple[int, bytes]]) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("wb") as f:
        f.write(HDR.pack(b"PSNP1\0\0\0", 1, PAGE, 1, len(pages)))
        for addr, data in pages:
            assert len(data) == PAGE
            f.write(REC.pack(addr, addr, 0, 0))
            f.write(data)


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("out", type=Path)
    args = ap.parse_args()
    random.seed(7)

    t0 = bytes([0x41]) * PAGE
    t1 = bytes(random.getrandbits(8) for _ in range(PAGE))
    t2 = bytes([0x43]) * PAGE
    base = [(0x100000, t0), (0x101000, t1), (0x102000, t2)]

    p0 = t0                      # exact; must be excluded
    p1 = bytearray(t1)
    p1[100:140] = b"z_delta synthetic delta payload".ljust(40, b".")[:40]
    p2 = bytes(random.getrandbits(8) for _ in range(PAGE))  # normal page
    p3 = bytes([0x44]) * PAGE    # no template
    app = [(0x100000, p0), (0x101000, bytes(p1)),
           (0x102000, p2), (0x200000, p3)]
    write_dump(args.out / "base.bin", base)
    write_dump(args.out / "app.bin", app)
    print(f"wrote {args.out/'base.bin'} and {args.out/'app.bin'}")


if __name__ == "__main__":
    main()
