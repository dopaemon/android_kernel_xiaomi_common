/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2022 Meta Platforms, Inc. and affiliates.
 * Copyright (c) 2022 Tejun Heo <tj@kernel.org>
 * Copyright (c) 2022 David Vernet <dvernet@meta.com>
 */
#include <stdio.h>
#include <errno.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <libgen.h>
#include <bpf/bpf.h>
#include "scx_common.h"
#include "scx_simple.skel.h"

const char help_fmt[] =
"A simple sched_ext scheduler.\n"
"\n"
"See the top-level comment in .bpf.c for more details.\n"
"\n"
"Usage: %s [-f] [-p]\n"
"\n"
"  -f            Use FIFO scheduling instead of weighted vtime scheduling\n"
"  -p            Switch only tasks on SCHED_EXT policy instead of all\n"
"  -h            Display this help and exit\n";

static volatile sig_atomic_t exit_req;

static void sigint_handler(int simple)
{
	exit_req = 1;
}

static int read_stats(struct scx_simple *skel, __u64 *stats, __u64 *counts,
		      int nr_cpus)
{
	__u32 idx;

	memset(stats, 0, sizeof(stats[0]) * 2);

	for (idx = 0; idx < 2; idx++) {
		int ret, cpu;

		ret = bpf_map_lookup_elem(bpf_map__fd(skel->maps.stats),
					  &idx, counts);
		if (ret < 0)
			return ret;
		for (cpu = 0; cpu < nr_cpus; cpu++)
			stats[idx] += counts[cpu];
	}
	return 0;
}

int main(int argc, char **argv)
{
	struct scx_simple *skel;
	struct bpf_link *link;
	__u64 *counts;
	int opt, nr_cpus, ret = EXIT_SUCCESS;

	signal(SIGINT, sigint_handler);
	signal(SIGTERM, sigint_handler);

	libbpf_set_strict_mode(LIBBPF_STRICT_ALL);

	skel = scx_simple__open();
	SCX_BUG_ON(!skel, "Failed to open skel");

	while ((opt = getopt(argc, argv, "fph")) != -1) {
		switch (opt) {
		case 'f':
			skel->rodata->fifo_sched = true;
			break;
		case 'p':
			skel->rodata->switch_partial = true;
			break;
		default:
			fprintf(stderr, help_fmt, basename(argv[0]));
			scx_simple__destroy(skel);
			return opt != 'h';
		}
	}

	nr_cpus = libbpf_num_possible_cpus();
	SCX_BUG_ON(nr_cpus <= 0, "Cannot determine the number of possible CPUs");
	counts = calloc(nr_cpus, sizeof(*counts));
	SCX_BUG_ON(!counts, "Cannot allocate per-CPU statistics");
	SCX_BUG_ON(scx_simple__load(skel), "Failed to load skel");

	link = bpf_map__attach_struct_ops(skel->maps.simple_ops);
	SCX_BUG_ON(!link, "Failed to attach struct_ops");

	while (!exit_req && !uei_exited(&skel->bss->uei)) {
		__u64 stats[2];

		if (read_stats(skel, stats, counts, nr_cpus)) {
			perror("Reading scheduler statistics");
			ret = EXIT_FAILURE;
			break;
		}
		printf("local=%llu global=%llu\n", stats[0], stats[1]);
		fflush(stdout);
		sleep(1);
	}

	if (bpf_link__destroy(link))
		ret = EXIT_FAILURE;
	free(counts);
	uei_print(&skel->bss->uei);
	scx_simple__destroy(skel);
	return ret;
}
