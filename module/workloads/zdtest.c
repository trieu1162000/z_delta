/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * zdtest: controlled COW-lineage swap-path workload for z_delta.
 *
 * A parent process fills a private anonymous region and registers itself as
 * the template epoch.  Children inherit the region through fork(), dirty a
 * configurable fraction of its pages (breaking COW), and then push those
 * private pages through the swap path with MADV_PAGEOUT.  The same binary
 * runs the zram baseline when registration is disabled.
 *
 * Usage:
 *   zdtest run  <children> <template_mb> <cow_pct> <rounds> [register]
 *   zdtest hold <children> <template_mb> <cow_pct> <rounds> [register] <sec>
 *   zdtest stress <children> <template_mb> <cow_pct> <rounds>
 *
 * "hold" keeps the swapped pages resident in the compressed store while the
 * caller samples mm_stat/zdelta_stat, then releases the children to read the
 * pages back and verify them.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define PAGE 4096UL

static int g_div_bytes = 1;

static long now_us(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000000L + ts.tv_nsec / 1000L;
}

static int write_file(const char *path, const char *val)
{
	int fd = open(path, O_WRONLY);
	ssize_t n;

	if (fd < 0)
		return -1;
	n = write(fd, val, strlen(val));
	close(fd);
	return n == (ssize_t)strlen(val) ? 0 : -1;
}

static inline unsigned char pattern(unsigned long off)
{
	return (unsigned char)((off * 131 + (off >> 12) * 17) & 0xff);
}

static inline unsigned long long splitmix64(unsigned long long x)
{
	x += 0x9e3779b97f4a7c15ULL;
	x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
	x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
	return x ^ (x >> 31);
}

static inline unsigned char mutation(unsigned long off)
{
	return (unsigned char)(splitmix64(off) & 0xff);
}

static void fill_region(unsigned char *p, size_t len)
{
	size_t i;

	for (i = 0; i < len; i++)
		p[i] = pattern(i);
}

static int check_region(unsigned char *p, size_t len, int dirty_pct)
{
	size_t i;
	int bad = 0;

	for (i = 0; i < len; i += PAGE) {
		int j;

		for (j = 0; j < g_div_bytes; j++) {
			unsigned char want = pattern(i + j);

			if (dirty_pct && ((i / PAGE) * 100 / (len / PAGE)) < (size_t)dirty_pct)
				want ^= mutation(i + j);
			if (p[i + j] != want)
				bad++;
		}
	}
	return bad;
}

int main(int argc, char **argv)
{
	const char *mode;
	int nkids, cow_pct, rounds, do_register = 0;
	int hold_sec = 0;
	int do_lkm = 0;
	int div_bytes = 1;
	size_t tmpl_len;
	unsigned char *base;
	int p1[2], p2[2];
	int r, k;
	long t0;

	if (argc < 6) {
		fprintf(stderr, "usage: %s run|hold|stress kids tmpl_mb cow_pct rounds [register] [hold_sec]\n", argv[0]);
		return 2;
	}
	mode = argv[1];
	nkids = atoi(argv[2]);
	tmpl_len = (size_t)atoi(argv[3]) << 20;
	cow_pct = atoi(argv[4]);
	rounds = atoi(argv[5]);
	if (argc > 6 && !strcmp(argv[6], "register"))
		do_register = 1;
	if (argc > 7)
		hold_sec = atoi(argv[7]);
	if (argc > 8 && !strcmp(argv[8], "lkm"))
		do_lkm = 1;
	if (argc > 9)
		div_bytes = atoi(argv[9]);
	if (div_bytes < 1 || (size_t)div_bytes > PAGE)
		div_bytes = 1;
	g_div_bytes = div_bytes;
	if (nkids <= 0 || tmpl_len < PAGE || cow_pct < 0 || cow_pct > 100 || rounds <= 0)
		return 2;

	base = mmap(NULL, tmpl_len, PROT_READ | PROT_WRITE,
		    MAP_PRIVATE | MAP_ANONYMOUS | MAP_POPULATE, -1, 0);
	if (base == MAP_FAILED) {
		perror("mmap");
		return 1;
	}
	fill_region(base, tmpl_len);
	madvise(base, tmpl_len, MADV_WILLNEED);
	if (check_region(base, tmpl_len, 0)) {
		fprintf(stderr, "template self-check failed\n");
		return 1;
	}

	if (do_register) {
		char buf[32];
		const char *path = do_lkm ? "/sys/kernel/zdelta/register_root" :
					    "/sys/kernel/mm/zdelta/register_zygote";

		snprintf(buf, sizeof(buf), "%d", getpid());
		if (write_file(path, buf)) {
			perror("register_root");
			return 1;
		}
	}

	if (!strcmp(mode, "single")) {
		size_t pages = tmpl_len / PAGE;
		size_t dirty_pages = pages * cow_pct / 100;
		long sweep_us = 0, restore_us = 0;
		int bad = 0;

		for (k = 0; k < rounds; k++) {
			size_t i;
			long a = now_us();

			for (i = 0; i < dirty_pages; i++) {
				int j;

				for (j = 0; j < div_bytes; j++)
					base[i * PAGE + j] ^= mutation(i * PAGE + j);
			}
			sweep_us += now_us() - a;
			a = now_us();
			if (madvise(base, dirty_pages * PAGE, MADV_PAGEOUT))
				perror("madvise");
			sweep_us += now_us() - a;
			a = now_us();
			bad += check_region(base, dirty_pages * PAGE, 100);
			restore_us += now_us() - a;
		}
		printf("SINGLE pages %zu rounds %d bad %d sweep_us %ld restore_us %ld\n",
		       dirty_pages, rounds, bad, sweep_us, restore_us);
		return bad ? 1 : 0;
	}

	if (hold_sec > 0) {
		if (pipe(p1) || pipe(p2)) {
			perror("pipe");
			return 1;
		}
	}

	t0 = now_us();
	for (k = 0; k < nkids; k++) {
		pid_t pid = fork();

		if (pid == 0) {
			int rep, bad = 0;
			long sweep_us = 0, restore_us = 0;
			size_t pages = tmpl_len / PAGE;
			size_t dirty_pages = pages * cow_pct / 100;
			size_t i;

			if (hold_sec > 0) {
				close(p1[0]);
				close(p2[1]);
			}
			for (rep = 0; rep < rounds; rep++) {
				long a = now_us();

				for (i = 0; i < dirty_pages; i++) {
					int j;

					for (j = 0; j < div_bytes; j++)
						base[i * PAGE + j] ^= mutation(i * PAGE + j);
				}
				sweep_us += now_us() - a;

				a = now_us();
				if (madvise(base, dirty_pages * PAGE, MADV_PAGEOUT))
					perror("madvise");
				sweep_us += now_us() - a;

				if (hold_sec > 0 && rep == rounds - 1) {
					char c = 'x';

					if (write(p1[1], &c, 1) != 1)
						perror("write p1");
					if (read(p2[0], &c, 1) != 1)
						perror("read p2");
				}

				a = now_us();
				bad += check_region(base, dirty_pages * PAGE, 100);
				restore_us += now_us() - a;
			}
			printf("CHILD %d pages %zu rounds %d bad %d sweep_us %ld restore_us %ld\n",
			       k, dirty_pages, rounds, bad, sweep_us, restore_us);
			fflush(stdout);
			_exit(bad ? 1 : 0);
		}
		if (pid < 0) {
			perror("fork");
			return 1;
		}
	}

	if (hold_sec > 0) {
		char c;

		close(p1[1]);
		close(p2[0]);
		for (k = 0; k < nkids; k++)
			if (read(p1[0], &c, 1) != 1)
				perror("read p1");
		printf("ALL_STORED\n");
		fflush(stdout);
		sleep(hold_sec);
		for (k = 0; k < nkids; k++)
			if (write(p2[1], "y", 1) != 1)
				perror("write p2");
	}

	r = 0;
	for (k = 0; k < nkids; k++) {
		int st;

		wait(&st);
		if (!WIFEXITED(st) || WEXITSTATUS(st))
			r = 1;
	}
	printf("TOTAL us %ld children %d template_bytes %zu cow_pct %d rounds %d register %d rc %d\n",
	       now_us() - t0, nkids, tmpl_len, cow_pct, rounds, do_register, r);
	return r;
}
