// page_residency.c — check present/swap state of a list of virtual addresses.
// Android x86_64 diagnostic for the z_delta template-residency check.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define PAGE 4096

int main(int argc, char **argv)
{
	int pid = -1;
	const char *addr_file = NULL;
	char pm_path[64];
	FILE *f;
	int pmfd;
	uint64_t present = 0, swapped = 0, absent = 0, total = 0;
	char line[128];

	for (int i = 1; i < argc; i++) {
		if (!strncmp(argv[i], "--pid=", 6))
			pid = atoi(argv[i] + 6);
		else if (!strncmp(argv[i], "--addrs=", 8))
			addr_file = argv[i] + 8;
	}
	if (pid <= 0 || !addr_file) {
		fprintf(stderr, "usage: %s --pid=P --addrs=FILE\n", argv[0]);
		return 2;
	}
	snprintf(pm_path, sizeof(pm_path), "/proc/%d/pagemap", pid);
	pmfd = open(pm_path, O_RDONLY);
	if (pmfd < 0) {
		fprintf(stderr, "open %s: %s\n", pm_path, strerror(errno));
		return 1;
	}
	f = fopen(addr_file, "r");
	if (!f) {
		fprintf(stderr, "open %s: %s\n", addr_file, strerror(errno));
		return 1;
	}
	while (fgets(line, sizeof(line), f)) {
		unsigned long long addr;
		uint64_t e;
		off_t off;

		if (sscanf(line, "%llx", &addr) != 1 || !addr)
			continue;
		off = (off_t)(addr / PAGE) * 8;
		if (pread(pmfd, &e, 8, off) != 8) {
			absent++;
			total++;
			continue;
		}
		if ((e >> 63) & 1)
			present++;
		else if ((e >> 62) & 1)
			swapped++;
		else
			absent++;
		total++;
	}
	fclose(f);
	close(pmfd);
	printf("total=%llu present=%llu swapped=%llu absent=%llu\n",
	       (unsigned long long)total, (unsigned long long)present,
	       (unsigned long long)swapped, (unsigned long long)absent);
	return 0;
}
