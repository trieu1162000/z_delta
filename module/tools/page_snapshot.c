// page_snapshot.c — userspace headroom profiler for Paper M.
//
// Samples resident anonymous pages of a PID, then estimates:
//   zram-like:  sum LZ4(page)
//   dedup:      exact duplicates stored once
//   delta:      min(LZ4(page), LZ4(page XOR base)) with a zero/previous-VMA base
//   best:       min(zram, dedup, delta)
//
// This is a measurement tool, not a kernel module.  It uses Android's
// liblz4.so via dlopen so the compression matches zram's lz4 backend.
//
// Build: see module/tools/build_page_snapshot.sh
// Run (root): page_snapshot --pid=P [--max-pages=N] [--out=FILE]
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <dlfcn.h>
#include <sys/uio.h>

#define PAGE 4096
#define MAX_PAGES 50000
#define HASH_BITS 16
#define HASH_SIZE (1u << HASH_BITS)
#define META 16
#define ZERO_META 16

typedef int (*lz4_compress_fn)(const char *, char *, int, int);
typedef int (*lz4_bound_fn)(int);

struct ent {
	uint64_t hash;
	int page;
};

struct dump_hdr {
	char magic[8];
	uint32_t version;
	uint32_t page_size;
	uint32_t pid;
	uint32_t pages;
};

struct dump_rec {
	uint64_t addr;
	uint64_t vma_start;
	uint32_t lz4_size;
	uint32_t flags;
};

#define DF_ZERO 1u
#define DF_DUP  2u
#define DF_DELTA 4u
#define DUMP_MAGIC "PSNP1"

static int opt_pid = -1;
static int opt_max = MAX_PAGES;
static int opt_keep_shmem = 0;
static const char *opt_out = "/data/local/tmp/page_snapshot.txt";
static const char *opt_dump = NULL;

static uint64_t now_ns(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000000ull + ts.tv_nsec;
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

static int is_anon_name(const char *name)
{
	if (name[0] == '/')
		return 0;
	if (!strncmp(name, "[heap]", 6) || !strncmp(name, "[stack", 6) ||
	    !strncmp(name, "[anon:", 6) || !strncmp(name, "[anon_shmem:", 13))
		return 1;
	if (name[0] == '\0')
		return 1;
	return 0;
}

static int read_pagemap(int fd, uint64_t addr, uint64_t *entry)
{
	off_t off = (off_t)(addr / PAGE) * 8;

	if (pread(fd, entry, 8, off) != 8)
		return -1;
	return (*entry >> 63) & 1; /* present */
}

static int read_page(int pid, uint64_t addr, unsigned char *dst)
{
	struct iovec local = { .iov_base = dst, .iov_len = PAGE };
	struct iovec remote = { .iov_base = (void *)(uintptr_t)addr, .iov_len = PAGE };
	ssize_t n = process_vm_readv(pid, &local, 1, &remote, 1, 0);

	return n == PAGE ? 0 : -1;
}

static void die(const char *m)
{
	fprintf(stderr, "page_snapshot: %s: %s\n", m, strerror(errno));
	exit(1);
}

int main(int argc, char **argv)
{
	char maps_path[64], pm_path[64];
	FILE *maps, *out, *dump = NULL;
	struct dump_hdr dh;
	int pmfd;
	unsigned char *pages = NULL;
	struct ent *tab = NULL;
	lz4_compress_fn lz4_compress;
	lz4_bound_fn lz4_bound;
	void *lz4;
	int npages = 0, nzero = 0, ndup = 0, ndelta = 0, nread = 0;
	uint64_t zram = 0, dedup = 0, delta = 0, best = 0;
	uint64_t comp_ns = 0;
	char line[512];
	char *cbuf = NULL, *dbuf = NULL;
	unsigned char *prev = NULL, *xorbuf = NULL;
	int prev_valid = 0;
	uint64_t prev_start = 0;
	int bound;

	for (int i = 1; i < argc; i++) {
		if (!strncmp(argv[i], "--pid=", 6))
			opt_pid = atoi(argv[i] + 6);
		else if (!strncmp(argv[i], "--max-pages=", 12))
			opt_max = atoi(argv[i] + 12);
		else if (!strncmp(argv[i], "--out=", 6))
			opt_out = argv[i] + 6;
		else if (!strncmp(argv[i], "--dump=", 7))
			opt_dump = argv[i] + 7;
		else if (!strcmp(argv[i], "--keep-shmem"))
			opt_keep_shmem = 1;
	}
	if (opt_pid <= 0) {
		fprintf(stderr, "usage: %s --pid=P [--max-pages=N] [--out=FILE] "
			"[--dump=FILE] [--keep-shmem]\n", argv[0]);
		return 2;
	}
	if (opt_max > MAX_PAGES)
		opt_max = MAX_PAGES;

	lz4 = dlopen("liblz4.so", RTLD_NOW);
	if (!lz4)
		die("dlopen(liblz4.so)");
	lz4_compress = (lz4_compress_fn)dlsym(lz4, "LZ4_compress_default");
	lz4_bound = (lz4_bound_fn)dlsym(lz4, "LZ4_compressBound");
	if (!lz4_compress || !lz4_bound) {
		fprintf(stderr, "page_snapshot: liblz4 symbols missing\n");
		return 1;
	}
	bound = lz4_bound(PAGE);

	pages = calloc((size_t)opt_max, PAGE);
	tab = calloc(HASH_SIZE, sizeof(*tab));
	prev = malloc(PAGE);
	cbuf = malloc((size_t)bound);
	dbuf = malloc((size_t)bound);
	xorbuf = malloc(PAGE);
	if (!pages || !tab || !prev || !cbuf || !dbuf || !xorbuf)
		die("malloc");
	if (opt_dump) {
		dump = fopen(opt_dump, "wb");
		if (!dump)
			die("open dump");
		memset(&dh, 0, sizeof(dh));
		memcpy(dh.magic, DUMP_MAGIC, strlen(DUMP_MAGIC));
		dh.version = 1;
		dh.page_size = PAGE;
		dh.pid = (uint32_t)opt_pid;
		dh.pages = 0;
		if (fwrite(&dh, sizeof(dh), 1, dump) != 1)
			die("write dump header");
	}

	snprintf(maps_path, sizeof(maps_path), "/proc/%d/maps", opt_pid);
	snprintf(pm_path, sizeof(pm_path), "/proc/%d/pagemap", opt_pid);
	maps = fopen(maps_path, "r");
	if (!maps)
		die("open maps");
	pmfd = open(pm_path, O_RDONLY);
	if (pmfd < 0)
		die("open pagemap");

	while (fgets(line, sizeof(line), maps) && npages < opt_max) {
		unsigned long long start, end, off, ino;
		unsigned int maj, min;
		char perms[8], name[256] = "";
		int fields = sscanf(line, "%llx-%llx %7s %llx %x:%x %llu %255[^\n]",
				    &start, &end, perms, &off, &maj, &min, &ino, name);

		if (fields < 7 || perms[0] != 'r' || !is_anon_name(name))
			continue;
		if (!opt_keep_shmem && !strncmp(name, "[anon_shmem:", 13))
			continue;
		if (start != prev_start)
			prev_valid = 0;
		for (uint64_t a = start; a + PAGE <= end && npages < opt_max;
		     a += PAGE) {
			uint64_t ent;
			unsigned char *pg = pages + (size_t)npages * PAGE;
			uint64_t t0;

			if (read_pagemap(pmfd, a, &ent) != 1)
				continue;
			if (read_page(opt_pid, a, pg) != 0)
				continue;
			nread++;
			t0 = now_ns();

			/* zero page */
			int zero = 1;
			for (int i = 0; i < PAGE; i++)
				if (pg[i]) { zero = 0; break; }

			uint64_t hash = fnv1a(pg, PAGE);
			uint32_t h = (uint32_t)(hash & (HASH_SIZE - 1));
			int dup = 0;
			for (uint32_t probe = 0; probe < 64; probe++) {
				struct ent *e = &tab[(h + probe) & (HASH_SIZE - 1)];
				if (!e->page) { e->hash = hash; e->page = npages + 1; break; }
				if (e->hash == hash) {
					int op = e->page - 1;
					if (!memcmp(pages + (size_t)op * PAGE, pg, PAGE)) {
						dup = 1;
						break;
					}
				}
			}

			int cz = lz4_compress((const char *)pg, cbuf, PAGE, bound);
			if (cz <= 0 || cz >= PAGE) cz = PAGE;
			int cbase = 0, delta_win = 0;
			if (!zero) {
				int bz = lz4_compress((const char *)prev, dbuf, PAGE, bound);
				if (bz <= 0 || bz >= PAGE) bz = PAGE;
				for (int i = 0; i < PAGE; i++)
					xorbuf[i] = (unsigned char)(pg[i] ^ prev[i]);
				int cd = lz4_compress((const char *)xorbuf, dbuf, PAGE, bound);
				if (cd <= 0 || cd >= PAGE) cd = PAGE;
				cbase = cd + META;
				if (cbase > PAGE) cbase = PAGE;
				if (prev_valid && cbase < cz + META)
					delta_win = 1;
			}

			uint64_t pz = zero ? ZERO_META : (uint64_t)cz + META;
			uint64_t pd = dup ? 8 : pz;
			uint64_t pdelta = zero ? ZERO_META :
				(delta_win ? (uint64_t)cbase : (uint64_t)cz + META);
			uint64_t b = pz;

			if (pd < b) b = pd;
			if (pdelta < b) b = pdelta;
			zram += pz;
			dedup += pd;
			delta += pdelta;
			best += b;
			if (dup) ndup++;
			if (delta_win) ndelta++;
			if (zero) nzero++;

			if (dump) {
				struct dump_rec r;

				r.addr = a;
				r.vma_start = start;
				r.lz4_size = (uint32_t)cz;
				r.flags = (zero ? DF_ZERO : 0) |
					  (dup ? DF_DUP : 0) |
					  (delta_win ? DF_DELTA : 0);
				if (fwrite(&r, sizeof(r), 1, dump) != 1 ||
				    fwrite(pg, 1, PAGE, dump) != PAGE)
					die("write dump page");
			}

			memcpy(prev, pg, PAGE);
			prev_valid = 1;
			prev_start = start;
			comp_ns += now_ns() - t0;
			npages++;
		}
	}
	fclose(maps);
	close(pmfd);
	if (dump) {
		dh.pages = (uint32_t)npages;
		if (fseek(dump, 0, SEEK_SET) != 0 ||
		    fwrite(&dh, sizeof(dh), 1, dump) != 1)
			die("update dump header");
		fclose(dump);
	}

	out = fopen(opt_out, "w");
	if (!out)
		die("open out");
	fprintf(out, "pid=%d\n", opt_pid);
	fprintf(out, "pages=%d read=%d zero=%d exact_dup=%d delta_win=%d\n",
		npages, nread, nzero, ndup, ndelta);
	fprintf(out, "zram_lz4_bytes=%llu\n", (unsigned long long)zram);
	fprintf(out, "dedup_bytes=%llu\n", (unsigned long long)dedup);
	fprintf(out, "delta_bytes=%llu\n", (unsigned long long)delta);
	fprintf(out, "best_bytes=%llu\n", (unsigned long long)best);
	fprintf(out, "zram_ratio=1.000\n");
	if (zram) {
		fprintf(out, "best_ratio=%.4f\n", (double)best / (double)zram);
		fprintf(out, "dedup_ratio=%.4f\n", (double)dedup / (double)zram);
		fprintf(out, "delta_ratio=%.4f\n", (double)delta / (double)zram);
	}
	fprintf(out, "compress_ns=%llu ns_per_page=%llu\n",
		(unsigned long long)comp_ns,
		npages ? (unsigned long long)(comp_ns / (uint64_t)npages) : 0);
	fclose(out);
	printf("page_snapshot pid=%d pages=%d zram=%llu best=%llu "
	       "best_ratio=%.4f out=%s\n", opt_pid, npages,
	       (unsigned long long)zram, (unsigned long long)best,
	       zram ? (double)best / (double)zram : 1.0, opt_out);
	return 0;
}
