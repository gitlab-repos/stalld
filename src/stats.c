#define _GNU_SOURCE
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <syslog.h>
#include <sys/param.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>
#include <linux/sched.h>
#include <sys/file.h>

#include "stalld.h"

	       

void timestamp(struct timespec *t)
{
	int ret = clock_gettime(CLOCK_MONOTONIC, t);

	if (ret == -1)
		warn("timestamp failed: %s\n", strerror(errno));
}

static unsigned long subts(struct timespec *start, struct timespec *end)
{
	unsigned long sll = (start->tv_sec * NSEC_PER_SEC) + start->tv_nsec;
	unsigned long ell = (end->tv_sec * NSEC_PER_SEC) + end->tv_nsec;
	return (ell - sll);
}

static unsigned long ns2us(unsigned long nsval)
{
	return nsval / 1000;
}

#define REPORT_INTERVAL 5
void show_summary(void)
{
	static int interval = 1;
	struct task_info *t;

	/* display time vals */
	if (config_verbose && interval-- <= 0) {
		const time_t now = time(NULL);
		const struct tm *tmnow = localtime(&now);
		char datebuf[80];

		show_stats();
		strftime(datebuf, sizeof(datebuf), "%c", tmnow);
		info(1, "%s: stalld:  Watching: %d; Boosting: %d\n", datebuf,
		     num_tasks_in_lists(watching), num_tasks_in_lists(boosting));
		interval = REPORT_INTERVAL;
		if ((t = find_soonest_boost())) {
			int secs_to_boost = config_starving_threshold - get_task_wait(t, time(NULL));
			if (secs_to_boost != config_starving_threshold)
				info(1, "Task %s (%d) is next boost in %d seconds\n",
				     t->comm, t->pid, secs_to_boost);
		}
	}
}

void update_times(struct timespec *start, struct timespec *parse,
		  struct timespec *apply, struct timespec *check,
		  struct timespec *boost)
{
	if (start != NULL && parse != NULL) {
		ulong n = ns2us(subts(start, parse));
		info(3, "parsing: %lu us; ", n);
		stats.cur_parse_time = n;
		if (n > stats.max_parse_time)
			stats.max_parse_time = n;
	}
	if (parse != NULL && apply != NULL) {
		ulong n = ns2us(subts(parse, apply));
		info(3, "applying: %lu us; ", n);
		stats.cur_apply_time = n;
		if (n > stats.max_apply_time)
			stats.max_apply_time = n;
	}
	if (apply != NULL && check != NULL) {
		ulong n = ns2us(subts(parse, check));
		info(3, "stall check: %lu us; ", n);
		stats.cur_stall_check = n;
		if (n > stats.max_stall_check)
			stats.max_stall_check = n;
	}
	if (check != NULL && boost != NULL) {
		ulong n = ns2us(subts(check, boost));
		info(3, "boosting: %lu us; ", n);
		stats.cur_boost_check = n;
		if (n > stats.max_boost_check)
			stats.max_boost_check = n;
	}
	if (start != NULL && boost != NULL) {
		ulong n = ns2us(subts(start, boost));
		info(3, "total: %lu us", n);
		stats.cur_loop_time = n;
		if (n > stats.max_loop_time)
			stats.max_loop_time = n;
	}
	info(3, "\n");
}

