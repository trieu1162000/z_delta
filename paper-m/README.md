# Paper M draft

Workshop-style draft: *z_delta: Zygote-Template Delta Compression for Android
Compressed Memory*.

Build:

```sh
cd paper-m
latexmk -pdf paper-m.tex
cp paper-m.pdf ../site/assets/paper-m.pdf
```

The PDF is intentionally conservative: it reports the measured
compressed-store proxy (9.57% net versus zram Zstd), the kernel store
prototype, and the negative content-search result.  It does not claim a full
zram replacement or system physical-RAM reduction.
