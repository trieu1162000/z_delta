// template_search_bench.c — Content-search benchmark.
//
// Can a standalone block device find the right zygote template *without* the
// app VMA, using only page content?  This benchmark builds a 64 B chunk
// inverted index over all zygote templates, then compares
//   page Zstd
//   same-VA delta (oracle-ish)
//   content-search delta (top-1 and top-4 candidates)
// on the same pages.  It also reports search/compress/restore time.
#define _GNU_SOURCE
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <zstd.h>

#define PAGE 4096
#define CHUNK 64
#define NCHUNK (PAGE / CHUNK)
#define HBITS 20
#define HSIZE (1u << HBITS)
#define MAX_CHAIN 8
#define MAX_TMPL 20000
#define MAX_PAGES 8000
#define META 16
#define ZLEVEL 3

typedef struct {
	char magic[8];
	uint32_t version, page_size, pid, pages;
} __attribute__((packed)) hdr_t;
typedef struct {
	uint64_t addr, vma_start;
	uint32_t lz4_size, flags;
} __attribute__((packed)) rec_t;
typedef struct {
	rec_t r;
	unsigned char *data;
} page_t;
typedef struct {
	uint32_t tid, next;
} cent_t;

static uint64_t now_ns(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC_RAW, &ts);
	return (uint64_t)ts.tv_sec * 1000000000ull + ts.tv_nsec;
}

static void die(const char *m)
{
	fprintf(stderr, "template_search: %s: %s\n", m, strerror(errno));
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
		die("header");
	if (memcmp(h.magic, "PSNP1", 5) || h.page_size != PAGE)
		die("bad dump");
	p = calloc(h.pages, sizeof(*p));
	if (!p)
		die("calloc");
	for (uint32_t i = 0; i < h.pages; i++) {
		if (fread(&p[i].r, sizeof(rec_t), 1, f) != 1)
			die("rec");
		p[i].data = malloc(PAGE);
		if (!p[i].data || fread(p[i].data, 1, PAGE, f) != PAGE)
			die("page");
	}
	fclose(f);
	*npages = h.pages;
	return p;
}

static uint64_t hash64(const unsigned char *p, size_t n)
{
	uint64_t h = 1469598103934665603ull;

	for (size_t i = 0; i < n; i++) {
		h ^= p[i];
		h *= 1099511628211ull;
	}
	return h;
}

static int cmp_addr(const void *a, const void *b)
{
	const page_t *pa = a, *pb = b;

	return pa->r.addr < pb->r.addr ? -1 : pa->r.addr > pb->r.addr;
}

static int find_base(page_t *base, int n, uint64_t addr)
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

static int cmp_u64(const void *a, const void *b)
{
	uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;

	return x < y ? -1 : x > y;
}

static void report(const char *name, uint64_t *a, int n)
{
	uint64_t sum = 0;

	if (!n)
		return;
	for (int i = 0; i < n; i++)
		sum += a[i];
	qsort(a, n, sizeof(*a), cmp_u64);
	printf("%s n=%d mean=%llu p50=%llu p95=%llu p99=%llu\n", name, n,
	       (unsigned long long)(sum / n), (unsigned long long)a[n / 2],
	       (unsigned long long)a[n * 95 / 100],
	       (unsigned long long)a[n * 99 / 100]);
}

struct cand {
	uint32_t tid;
	uint16_t cnt;
};

static int cmp_cand(const void *a, const void *b)
{
	const struct cand *x = a, *y = b;

	return x->cnt < y->cnt ? 1 : x->cnt > y->cnt;
}

int main(int argc, char **argv)
{
	const char *base_path = NULL;
	const char **apps = calloc(argc, sizeof(*apps));
	int napps = 0, nbase, max_pages = 6000;
	int topk = 1;
	page_t *base;
	uint32_t *head;
	cent_t *ents;
	int nent = 0;
	uint16_t *cnt;
	uint32_t *touched;
	uint32_t *seen;
	int ntouched = 0;
	char *cbuf, *dbuf, *xbuf;
	size_t zbound;
	uint64_t *t_page, *t_same, *t_search, *t_store, *t_rest;
	int np = 0, ns = 0, nsearch = 0, nstore = 0, nrest = 0;
	uint64_t bytes_page = 0, bytes_same = 0, bytes_search = 0;
	int bad = 0, exact = 0;

	for (int i = 1; i < argc; i++) {
		if (!strncmp(argv[i], "--base=", 7))
			base_path = argv[i] + 7;
		else if (!strncmp(argv[i], "--app=", 6))
			apps[napps++] = argv[i] + 6;
		else if (!strncmp(argv[i], "--topk=", 7))
			topk = atoi(argv[i] + 7);
		else if (!strncmp(argv[i], "--max-pages=", 12))
			max_pages = atoi(argv[i] + 12);
	}
	if (!base_path || !napps) {
		fprintf(stderr, "usage: %s --base=B --app=A [--topk=1] "
			"[--max-pages=N]\n", argv[0]);
		return 2;
	}
	base = load_dump(base_path, &nbase);
	qsort(base, nbase, sizeof(*base), cmp_addr);
	zbound = ZSTD_compressBound(PAGE);
	cbuf = malloc(zbound);
	dbuf = malloc(PAGE);
	xbuf = malloc(PAGE);
	head = malloc(HSIZE * sizeof(*head));
	ents = malloc((size_t)nbase * NCHUNK * sizeof(*ents));
	cnt = calloc(nbase, sizeof(*cnt));
	touched = malloc(nbase * sizeof(*touched));
	seen = calloc(nbase, sizeof(uint32_t));
	t_page = calloc(MAX_PAGES, 8);
	t_same = calloc(MAX_PAGES, 8);
	t_search = calloc(MAX_PAGES, 8);
	t_store = calloc(MAX_PAGES, 8);
	t_rest = calloc(MAX_PAGES, 8);
	if (!cbuf || !dbuf || !xbuf || !head || !ents || !cnt || !touched ||
	    !seen || !t_page || !t_same || !t_search || !t_store || !t_rest)
		die("malloc");
	memset(head, 0xff, HSIZE * sizeof(*head));

	for (int i = 0; i < nbase; i++) {
		for (int c = 0; c < NCHUNK; c++) {
			uint64_t h = hash64(base[i].data + c * CHUNK, CHUNK);
			uint32_t b = (uint32_t)(h & (HSIZE - 1));
			int n = 0;
			for (uint32_t e = head[b]; e != UINT32_MAX; e = ents[e].next) {
				if (++n >= MAX_CHAIN)
					break;
			}
			if (n >= MAX_CHAIN)
				continue;
			ents[nent].tid = (uint32_t)i;
			ents[nent].next = head[b];
			head[b] = (uint32_t)nent++;
		}
	}

	for (int ai = 0; ai < napps && np < max_pages; ai++) {
		int ntarget;
		page_t *target = load_dump(apps[ai], &ntarget);

		for (int i = 0; i < ntarget && np < max_pages; i++) {
			int bi = find_base(base, nbase, target[i].r.addr);
			uint64_t t0;
			size_t pz, dz, best;
			int best_tid = -1;
			int is_exact = bi >= 0 &&
				!memcmp(base[bi].data, target[i].data, PAGE);

			if (is_exact) {
				exact++;
				continue;
			}
			t0 = now_ns();
			pz = ZSTD_compress(cbuf, zbound, target[i].data, PAGE,
					   ZLEVEL);
			t0 = now_ns() - t0;
			if (ZSTD_isError(pz))
				die("page zstd");
			t_page[np] = t0;
			bytes_page += pz + META;
			best = pz + META;

			/* same-VA oracle */
			if (bi >= 0) {
				for (int k = 0; k < PAGE; k++)
					xbuf[k] = target[i].data[k] ^ base[bi].data[k];
				t0 = now_ns();
				dz = ZSTD_compress(cbuf, zbound, xbuf, PAGE, ZLEVEL);
				t0 = now_ns() - t0;
				if (!ZSTD_isError(dz) && dz + META < best)
					best = dz + META;
				t_same[ns] = t0;
				ns++;
			}
			bytes_same += best;

			/* content search */
			t0 = now_ns();
			ntouched = 0;
			for (int c = 0; c < NCHUNK; c++) {
				uint64_t h = hash64(target[i].data + c * CHUNK, CHUNK);
				uint32_t b = (uint32_t)(h & (HSIZE - 1));
				int n = 0;
				for (uint32_t e = head[b]; e != UINT32_MAX;
				     e = ents[e].next) {
					uint32_t tid = ents[e].tid;
					if (seen[tid] != (uint32_t)(np + 1)) {
						seen[tid] = (uint32_t)(np + 1);
						cnt[tid] = 0;
						touched[ntouched++] = tid;
					}
					if (cnt[tid] < 65535)
						cnt[tid]++;
					if (++n >= MAX_CHAIN)
						break;
				}
			}
			uint64_t search_ns = now_ns() - t0;
			t_search[np] = search_ns;
			nsearch++;
			/* topk candidates with at least 4 shared chunks */
			struct cand *cs = malloc(ntouched * sizeof(*cs));
			int nc = 0;
			for (int j = 0; j < ntouched; j++) {
				uint32_t tid = touched[j];
				if (cnt[tid] >= 4) {
					cs[nc].tid = tid;
					cs[nc].cnt = cnt[tid];
					nc++;
				}
			}
			qsort(cs, nc, sizeof(*cs), cmp_cand);
			size_t search_best = pz + META;
			for (int j = 0; j < nc && j < topk; j++) {
				uint32_t tid = cs[j].tid;
				for (int k = 0; k < PAGE; k++)
					xbuf[k] = target[i].data[k] ^ base[tid].data[k];
				dz = ZSTD_compress(cbuf, zbound, xbuf, PAGE, ZLEVEL);
				if (!ZSTD_isError(dz) && dz + META < search_best) {
					search_best = dz + META;
					best_tid = tid;
				}
			}
			free(cs);
			bytes_search += search_best;
			if (best_tid >= 0) {
				/* restore the best content candidate */
				for (int k = 0; k < PAGE; k++)
					xbuf[k] = target[i].data[k] ^ base[best_tid].data[k];
				dz = ZSTD_compress(cbuf, zbound, xbuf, PAGE, ZLEVEL);
				t_store[nstore++] = now_ns() - t0;
				t0 = now_ns();
				size_t out = ZSTD_decompress(dbuf, PAGE, cbuf, dz);
				for (int k = 0; k < PAGE; k++)
					dbuf[k] ^= base[best_tid].data[k];
				t_rest[nrest++] = now_ns() - t0;
				if (ZSTD_isError(out) || out != PAGE ||
				    memcmp(dbuf, target[i].data, PAGE))
					bad++;
			}
			for (int j = 0; j < ntouched; j++)
				seen[touched[j]] = 0;
			np++;
		}
		for (int i = 0; i < ntarget; i++)
			free(target[i].data);
		free(target);
	}
	printf("pages=%d exact=%d topk=%d page_bytes=%llu same_va_bytes=%llu "
	       "search_bytes=%llu bad=%d\n", np, exact, topk,
	       (unsigned long long)bytes_page,
	       (unsigned long long)bytes_same,
	       (unsigned long long)bytes_search, bad);
	printf("same_vs_page=%.2f%% search_vs_page=%.2f%% "
	       "search_vs_same=%.2f%%\n",
	       (1.0 - (double)bytes_same / bytes_page) * 100,
	       (1.0 - (double)bytes_search / bytes_page) * 100,
	       (1.0 - (double)bytes_search / bytes_same) * 100);
	report("search", t_search, nsearch);
	report("page_comp", t_page, np);
	report("same_comp", t_same, ns);
	report("store_comp", t_store, nstore);
	report("restore", t_rest, nrest);
	return bad ? 1 : 0;
}
