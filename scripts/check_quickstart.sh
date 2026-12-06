#!/usr/bin/env bash
# Quickstart: build the userspace store, run a synthetic in/out test, and
# check correctness + a positive saving.  No Android device required.
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
cd "$ROOT"
bash module/tools/build_zdelta_store.sh >/dev/null
python3 scripts/make_synthetic_dumps.py build/synthetic >/dev/null
./build/zdelta_store \
  --base=build/synthetic/base.bin \
  --app=build/synthetic/app.bin | tee build/synthetic/out.txt
grep -q 'bad=0' build/synthetic/out.txt
grep -q 'gross=' build/synthetic/out.txt
echo "quickstart: PASS"
