// zdelta_store.c — userspace prototype of the zygote-template delta store.
//
// Not a kernel module.  It implements the full in/out path on captured page
// dumps so the byte win, classifier hit rate, compression/restore cost, and
// correctness can be checked before any kernel work.
//
// Policy:
//   - exact same-VA zygote page: already COW-shared, not stored;
//   - same-VA differing page: store Zstd(page XOR template) if smaller than
//     Zstd(page), else store Zstd(page);
//   - no template: store Zstd(page).
//
// Build: module/tools/build_zdelta_store.sh
// Run:   build/zdelta_store --base=zygote.bin --app=app1.bin --app=app2.bin
#define _GNU_SOURCE
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <zstd.h>

#define PAGE 4096
#define META 16
#define ZLEVEL 3

typedef struct {
	char magic[8];
	uint32_t version;
	uint32_t page_size;
	uint32_t pid;
	uint32_t pages;
} __attribute__((packed)) hdr_t;

typedef struct {
	uint64_t addr;
	uint64_t vma_start;
	uint32_t lz4_size;
	uint32_t flags;
} __attribute__((packed)) rec_t;

typedef struct {
	rec_t r;
	unsigned char *data;
} page_t;

enum { STORE_PAGE = 0, STORE_DELTA = 1 };

typedef struct {
	uint8_t type;
	uint32_t tmpl;
	uint32_t len;
	uint64_t hash;
	unsigned char *blob;
} srec_t;

static uint64_t now_ns(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC_RAW, &ts);
	return (uint64_t)ts.tv_sec * 1000000000ull + ts.tv_nsec;
}

static void die(const char *m)
{
	fprintf(stderr, "zdelta_store: %s: %s\n", m, strerror(errno));
	exit(1);
}

static page_t *load_dump(const char *path, int *npages)
{
	FILE *f = fopen(path, "rb");
	hdr_t h;
	page_t *p;

	if (!f)
		die(path);
	if (fread(&h, sizeof(h), 1, f) != 1)
		die("read header");
	if (memcmp(h.magic, "PSNP1", 5) || h.version != 1 ||
	    h.page_size != PAGE)
		die("bad dump");
	p = calloc(h.pages, sizeof(*p));
	if (!p)
		die("calloc");
	for (uint32_t i = 0; i < h.pages; i++) {
		if (fread(&p[i].r, sizeof(rec_t), 1, f) != 1)
			die("read record");
		p[i].data = malloc(PAGE);
		if (!p[i].data || fread(p[i].data, 1, PAGE, f) != PAGE)
			die("read page");
	}
	fclose(f);
	*npages = (int)h.pages;
	return p;
}

static int cmp_addr(const void *a, const void *b)
{
	const page_t *pa = a, *pb = b;

	return pa->r.addr < pb->r.addr ? -1 : pa->r.addr > pb->r.addr;
}

static int base_index(page_t *base, int n, uint64_t addr)
{
	int lo = 0, hi = n - 1;

	while (lo <= hi) {
		int mid = lo + (hi - lo) / 2;
		if (base[mid].r.addr == addr)
			return mid;
		if (base[mid].r.addr < addr)
			lo = mid + 1;
		else
			hi = mid - 1;
	}
	return -1;
}

static uint64_t fnv1a(const unsigned char *p, size_t n)
{
	uint64_t h = 1469598103934665603ull;

	for (size_t i = 0; i < n; i++) {
		h ^= p[i];
		h *= 1099511628211ull;
	}
	return h;
}

static int cmp_u64(const void *a, const void *b)
{
	uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;

	return x < y ? -1 : x > y;
}

static void report(const char *name, uint64_t *a, int n)
{
	uint64_t sum = 0;

	if (!n) {
		printf("%s n=0\n", name);
		return;
	}
	for (int i = 0; i < n; i++)
		sum += a[i];
	qsort(a, n, sizeof(*a), cmp_u64);
	printf("%s n=%d mean=%llu p50=%llu p95=%llu p99=%llu\n",
	       name, n, (unsigned long long)(sum / n),
	       (unsigned long long)a[n / 2],
	       (unsigned long long)a[(int)((int64_t)n * 95 / 100)],
	       (unsigned long long)a[(int)((int64_t)n * 99 / 100)]);
}

int main(int argc, char **argv)
{
	const char *base_path = NULL;
	const char **apps = calloc(argc, sizeof(*apps));
	int napps = 0, nbase;
	page_t *base;
	int bound;
	char *cbuf, *zbuf, *dbuf, *xbuf;
	uint8_t *used_tmpl;
	uint64_t zram_total = 0, store_total = 0;
	uint64_t exact_total = 0, delta_total = 0, normal_total = 0;
	uint64_t *t_page_c = calloc(1000000, 8);
	uint64_t *t_delta_c = calloc(1000000, 8);
	uint64_t *t_restore = calloc(1000000, 8);
	int npage = 0, tpage_n = 0, tdelta_n = 0, trest_n = 0;
	int bad = 0;

	for (int i = 1; i < argc; i++) {
		if (!strncmp(argv[i], "--base=", 7))
			base_path = argv[i] + 7;
		else if (!strncmp(argv[i], "--app=", 6))
			apps[napps++] = argv[i] + 6;
	}
	if (!base_path || !napps) {
		fprintf(stderr, "usage: %s --base=ZYGOTE.bin --app=APP.bin ...\n",
			argv[0]);
		return 2;
	}
	base = load_dump(base_path, &nbase);
	qsort(base, nbase, sizeof(*base), cmp_addr);
	bound = ZSTD_compressBound(PAGE);
	cbuf = malloc(bound);
	zbuf = malloc(bound);
	dbuf = malloc(PAGE);
	xbuf = malloc(PAGE);
	used_tmpl = calloc(nbase, 1);
	if (!cbuf || !zbuf || !dbuf || !xbuf || !used_tmpl ||
	    !t_page_c || !t_delta_c || !t_restore)
		die("malloc");

	for (int ai = 0; ai < napps; ai++) {
		int ntarget;
		page_t *target = load_dump(apps[ai], &ntarget);
		srec_t *recs = calloc(ntarget, sizeof(*recs));
		uint64_t zram = 0, store = 0, exact = 0, delta = 0, normal = 0;
		int nr = 0;

		if (!recs)
			die("calloc recs");
		for (int i = 0; i < ntarget; i++) {
			page_t *pg = &target[i];
			int bi = base_index(base, nbase, pg->r.addr);
			int chosen_delta = 0;
			uint64_t t0;
			size_t pz, dz = 0;
			uint64_t h;

			if (bi >= 0 && !memcmp(base[bi].data, pg->data, PAGE)) {
				exact++;
				continue;
			}
			h = fnv1a(pg->data, PAGE);

			t0 = now_ns();
			pz = ZSTD_compress(zbuf, bound, pg->data, PAGE, ZLEVEL);
			t_page_c[tpage_n++] = now_ns() - t0;
			if (ZSTD_isError(pz))
				die("zstd page");

			if (bi >= 0) {
				for (int k = 0; k < PAGE; k++)
					xbuf[k] = pg->data[k] ^ base[bi].data[k];
				t0 = now_ns();
				dz = ZSTD_compress(cbuf, bound, xbuf, PAGE, ZLEVEL);
				t_delta_c[tdelta_n++] = now_ns() - t0;
				if (!ZSTD_isError(dz) && dz + META < pz + META) {
					chosen_delta = 1;
					used_tmpl[bi] = 1;
				}
			}

			if (chosen_delta) {
				recs[nr].type = STORE_DELTA;
				recs[nr].tmpl = (uint32_t)bi;
				recs[nr].len = (uint32_t)dz;
				recs[nr].blob = malloc(dz);
				if (!recs[nr].blob)
					die("malloc blob");
				memcpy(recs[nr].blob, cbuf, dz);
				recs[nr].hash = h;
				store += dz + META;
				delta++;
			} else {
				recs[nr].type = STORE_PAGE;
				recs[nr].tmpl = 0;
				recs[nr].len = (uint32_t)pz;
				recs[nr].blob = malloc(pz);
				if (!recs[nr].blob)
					die("malloc blob");
				memcpy(recs[nr].blob, zbuf, pz);
				recs[nr].hash = h;
				store += pz + META;
				normal++;
			}
			zram += pz + META;
			nr++;
			npage++;
		}

		for (int i = 0; i < nr; i++) {
			size_t out;
			uint64_t t0;

			t0 = now_ns();
			if (recs[i].type == STORE_DELTA) {
				out = ZSTD_decompress(dbuf, PAGE, recs[i].blob,
						      recs[i].len);
				if (ZSTD_isError(out) || out != PAGE) {
					bad++;
				} else {
					for (int k = 0; k < PAGE; k++)
						dbuf[k] ^= base[recs[i].tmpl].data[k];
				}
			} else {
				out = ZSTD_decompress(dbuf, PAGE, recs[i].blob,
						      recs[i].len);
				if (ZSTD_isError(out) || out != PAGE)
					bad++;
			}
			t_restore[trest_n++] = now_ns() - t0;
			if (fnv1a((unsigned char *)dbuf, PAGE) != recs[i].hash)
				bad++;
		}

		printf("app=%s pages=%d exact=%llu delta=%llu normal=%llu "
		       "zram_zstd=%llu store_zstd=%llu gross=%.2f%%\n",
		       apps[ai], ntarget, (unsigned long long)exact,
		       (unsigned long long)delta, (unsigned long long)normal,
		       (unsigned long long)zram, (unsigned long long)store,
		       zram ? (1.0 - (double)store / zram) * 100 : 0);
		zram_total += zram;
		store_total += store;
		exact_total += exact;
		delta_total += delta;
		normal_total += normal;

		for (int i = 0; i < nr; i++)
			free(recs[i].blob);
		free(recs);
		for (int i = 0; i < ntarget; i++)
			free(target[i].data);
		free(target);
	}

	int nt = 0;
	uint64_t template_raw = 0, template_z = 0;
	for (int i = 0; i < nbase; i++) {
		if (!used_tmpl[i])
			continue;
		nt++;
		template_raw += PAGE;
		template_z += ZSTD_compress(zbuf, bound, base[i].data, PAGE,
					    ZLEVEL) + META;
	}
	printf("total pages=%d exact=%llu delta=%llu normal=%llu\n",
	       npage, (unsigned long long)exact_total,
	       (unsigned long long)delta_total,
	       (unsigned long long)normal_total);
	printf("zram_zstd=%llu store_zstd=%llu gross=%.2f%% "
	       "templates=%d raw=%llu zstd=%llu net_resident=%.2f%% "
	       "net_charged=%.2f%% bad=%d\n",
	       (unsigned long long)zram_total, (unsigned long long)store_total,
	       zram_total ? (1.0 - (double)store_total / zram_total) * 100 : 0,
	       nt, (unsigned long long)template_raw,
	       (unsigned long long)template_z,
	       zram_total ? (1.0 - (double)store_total / zram_total) * 100 : 0,
	       zram_total ? (1.0 - (double)(store_total + template_z) /
			     zram_total) * 100 : 0, bad);
	report("page_comp", t_page_c, tpage_n);
	report("delta_comp", t_delta_c, tdelta_n);
	report("restore", t_restore, trest_n);
	return bad ? 1 : 0;
}
