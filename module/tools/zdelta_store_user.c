// Userspace driver for the kernel template store.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define PAGE 4096
#define ZD_MAGIC 0x5a44

struct zd_add {
	uint32_t idx;
	unsigned char data[PAGE];
};
struct zd_put {
	uint64_t key;
	uint32_t tmpl, type, len, pad;
	uint64_t put_ns;
	unsigned char data[PAGE];
};
struct zd_get {
	uint64_t key;
	uint32_t type, len, bad, pad;
	uint64_t get_ns;
	unsigned char data[PAGE];
};
struct zd_stats {
	uint64_t templates, pages, stored_bytes, delta_pages, normal_pages, bad;
};

#define ZD_IOC_ADD _IOW(ZD_MAGIC, 1, struct zd_add)
#define ZD_IOC_PUT _IOWR(ZD_MAGIC, 2, struct zd_put)
#define ZD_IOC_GET _IOWR(ZD_MAGIC, 3, struct zd_get)
#define ZD_IOC_STATS _IOR(ZD_MAGIC, 4, struct zd_stats)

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

int main(int argc, char **argv)
{
	const char *path = argc > 1 ? argv[1] : "/data/local/tmp/kernel_store.bin";
	FILE *f = fopen(path, "rb");
	int fd = open("/dev/zdelta_store", O_RDWR);
	uint32_t ntmpl, npages;
	char magic[4];
	struct zd_add *a;
	struct zd_put *p;
	struct zd_get *g;
	struct zd_stats st;
	unsigned char **pages;
	uint32_t *tids;
	uint64_t *put_ns, *get_ns;
	uint64_t stored = 0;
	int bad = 0;

	if (!f || fd < 0) {
		fprintf(stderr, "open: %s fd=%d\n", strerror(errno), fd);
		return 1;
	}
	if (fread(magic, 1, 4, f) != 4 || memcmp(magic, "ZST1", 4) ||
	    fread(&ntmpl, 4, 1, f) != 1 || fread(&npages, 4, 1, f) != 1) {
		fprintf(stderr, "bad test file\n");
		return 1;
	}
	printf("file templates=%u pages=%u\n", ntmpl, npages);
	a = malloc(sizeof(*a));
	p = malloc(sizeof(*p));
	g = malloc(sizeof(*g));
	pages = calloc(npages, sizeof(*pages));
	tids = calloc(npages, sizeof(*tids));
	put_ns = calloc(npages, sizeof(*put_ns));
	get_ns = calloc(npages, sizeof(*get_ns));
	if (!a || !p || !g || !pages || !tids || !put_ns || !get_ns)
		return 1;

	for (uint32_t i = 0; i < ntmpl; i++) {
		a->idx = i;
		if (fread(a->data, 1, PAGE, f) != PAGE ||
		    ioctl(fd, ZD_IOC_ADD, a) < 0) {
			fprintf(stderr, "add template %u: %s\n", i, strerror(errno));
			return 1;
		}
	}
	for (uint32_t i = 0; i < npages; i++) {
		uint32_t tid;
		if (fread(&tid, 4, 1, f) != 1)
			return 1;
		pages[i] = malloc(PAGE);
		if (!pages[i] || fread(pages[i], 1, PAGE, f) != PAGE)
			return 1;
		tids[i] = tid;
		p->key = i;
		p->tmpl = tid;
		memcpy(p->data, pages[i], PAGE);
		if (ioctl(fd, ZD_IOC_PUT, p) < 0) {
			fprintf(stderr, "put %u: %s\n", i, strerror(errno));
			return 1;
		}
		stored += p->len;
		put_ns[i] = p->put_ns;
	}
	for (uint32_t i = 0; i < npages; i++) {
		g->key = i;
		if (ioctl(fd, ZD_IOC_GET, g) < 0) {
			fprintf(stderr, "get %u: %s\n", i, strerror(errno));
			return 1;
		}
		get_ns[i] = g->get_ns;
		if (g->bad || memcmp(g->data, pages[i], PAGE))
			bad++;
	}
	if (ioctl(fd, ZD_IOC_STATS, &st) < 0)
		return 1;
	printf("store templates=%llu pages=%llu stored=%llu delta=%llu "
	       "normal=%llu bad=%llu test_bad=%d avg=%llu\n",
	       (unsigned long long)st.templates,
	       (unsigned long long)st.pages,
	       (unsigned long long)st.stored_bytes,
	       (unsigned long long)st.delta_pages,
	       (unsigned long long)st.normal_pages,
	       (unsigned long long)st.bad, bad,
	       (unsigned long long)(npages ? stored / npages : 0));
	report("put_ns", put_ns, npages);
	report("get_ns", get_ns, npages);
	return bad ? 1 : 0;
}
