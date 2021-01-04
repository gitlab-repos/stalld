/*
 * Routines for maintaining stats about stalld actions and
 * maintaining shared memory segment for accessing stats
 *
 * SPDX-License-Identifier: GPL-2.0
 *
 * Copyright (C) 2020 Red Hat Inc, Clark Williams <williams@redhat.com>
 *
 */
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
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>
#include <linux/sched.h>
#include <sys/file.h>

#include "stalld.h"

/*
 * get the current time as a time_t
 */
void timestamp(struct timespec *t)
{
	int ret = clock_gettime(CLOCK_MONOTONIC, t);

	if (ret == -1)
		warn("timestamp failed: %s\n", strerror(errno));
}

/*
 * subtract the start timespec from the end timespec and return
 * a ulong nanosecond value
 */
static unsigned long subts(struct timespec *start, struct timespec *end)
{
	unsigned long sll = (start->tv_sec * NSEC_PER_SEC) + start->tv_nsec;
	unsigned long ell = (end->tv_sec * NSEC_PER_SEC) + end->tv_nsec;
	return (ell - sll);
}

/*
 * convert a nanosecond value to a microsecond value
 */
static unsigned long ns2us(unsigned long nsval)
{
	return nsval / 1000;
}

/*
 * file descriptor for accessing our shared memory segment
 */
#define SHM_PATH_SIZE 1024
static int rstat_fd = -1;
static char shm_name[SHM_PATH_SIZE];
/*
 * setup our shared memory segment for statistics
 */

/* Running status shared memory open */
static int rstat_shm_open(void)
{
	int fd;

	snprintf(shm_name, SHM_PATH_SIZE, "stalld%d", getpid());

	errno = 0;
	fd = shm_unlink(shm_name);

	if ((fd == -1) && (errno != ENOENT)) {
		warn("rstat_shm_open: shm_unlink(%s): %s\n", shm_name, strerror(errno));
		return fd;
	}

	errno = 9;
	fd = shm_open(shm_name, O_RDWR|O_CREAT|O_EXCL, S_IRUSR|S_IWUSR|S_IRGRP|S_IWGRP|S_IROTH|S_IWOTH);
	if (fd == -1)
		warn("rstat_shm_open: shm_open %s\n", strerror(errno));

	rstat_fd = fd;

	return fd;
}

static int rstat_ftruncate(int fd)
{
	int err;
	int len = _SC_PAGE_SIZE;

	errno = 0;
	err = ftruncate(fd, len);
	if (err)
		warn("rstat_ftruncate: ftruncate error %s\n", strerror(errno));

	return err;
}

static void *rstat_mmap(int fd)
{
	void *mptr;

	errno = 0;
	mptr = mmap(0, _SC_PAGE_SIZE, PROT_READ|PROT_WRITE, MAP_SHARED, fd, 0);

	if (mptr == (void*)-1)
		warn("rstat_mmap:  mmap error %s\n", strerror(errno));

	return mptr;
}

static int rstat_mlock(void *mptr)
{
	int err;

	errno = 0;
	err = mlock(mptr, _SC_PAGE_SIZE);
	if (err == -1)
		warn("rstat_mlock: mlock error %s\n", strerror(errno));

	return err;
}


static void rstat_cleanup(int stat, void *arg)
{
	char *path = (char *) arg;
	int ret = shm_unlink(path);

	if (ret == 0)
		info(1, "stalld: shared memory segment %s deleted\n",
		     path);
	else
		warn("stalld: unlink of shared mem segment /dev/shm/%s failed: %s\n",
		     path, strerror(errno));
}

void rstat_setup(void)
{
	int retval;
	void *mptr = NULL;
	int fd;

	fd = rstat_shm_open();
	if (fd < 0) {
		warn("rstat_setup: shared memory open failed: %s\n",
		     strerror(errno));
		goto rstat_err;
	}

	retval = rstat_ftruncate(fd);
	if (retval)
		goto rstat_munmap;

	mptr = rstat_mmap(fd);
	if (mptr == MAP_FAILED)
		goto rstat_close_unlink;

	retval = rstat_mlock(mptr);
	if (retval)
		goto rstat_munmap;

	on_exit(rstat_cleanup, shm_name);

	return;

rstat_munmap:
	munmap(mptr, _SC_PAGE_SIZE);
rstat_close_unlink:
	close(fd);
	shm_unlink(shm_name);
rstat_err:
	rstat_fd = -1;
	config_running_stats = false;
	return;
}

static void show_stats(void)
{
	int fd = rstat_fd;
	int retval;

	if (config_running_stats) {
		retval = rstat_ftruncate(fd);
		if (retval < 0) {
			warn("show_stats: failed to truncate shared memory segment: %s\n",
			     strerror(errno));
			return;
		}
		dprintf(fd, "-----\n");
		dprintf(fd, "stalld version %s started at %s", version, ctime(&stats.start));
		dprintf(fd, "Watching:          %7lu\n", stats.watching);
		dprintf(fd, "Boosting:          %7lu\n", stats.boosting);
		dprintf(fd, "Total Boosted:     %7lu\n", stats.total_boosts);
		dprintf(fd, "Current Loop Time: %7lu us\n", stats.cur_loop_time);
		dprintf(fd, "Max Loop Time:     %7lu us\n", stats.max_loop_time);
	}
	else {
		info(2,"max parse: %lu us, ", stats.max_parse_time);
		info(2,"max apply: %lu us, ", stats.max_apply_time);
		info(2,"max stall: %lu us, ", stats.max_stall_check);
		info(2,"max boost: %lu us, ", stats.max_boost_check);
		info(2,"max loop: %lu us\n", stats.max_loop_time);
	}
}

#define REPORT_INTERVAL 5
static void show_summary(void)
{
	static int interval = 1;
	struct task_info *t;

	/* display time vals */
	if (interval-- <= 0) {
		const time_t now = time(NULL);
		const struct tm *tmnow = localtime(&now);
		char datebuf[80];

		interval = REPORT_INTERVAL;
		show_stats();
		if (config_verbose) {
			strftime(datebuf, sizeof(datebuf), "%c", tmnow);
			info(1, "%s: stalld:  Watching: %d; Boosting: %d\n", datebuf,
			     num_tasks_in_lists(watching), num_tasks_in_lists(boosting));
			if ((t = find_soonest_boost())) {
				int secs_to_boost = config_starving_threshold - get_task_wait(t, time(NULL));
				if (secs_to_boost != config_starving_threshold) {
					if (rstat_fd >= 0)
						dprintf(rstat_fd, "Task %s (%d) is next boost in %d seconds\n",
							t->comm, t->pid, secs_to_boost);
					else
						info(1, "Task %s (%d) is next boost in %d seconds\n",
						     t->comm, t->pid, secs_to_boost);
				}
			}
		}
	}
}

void update_times(struct timespec *start, struct timespec *parse,
		  struct timespec *apply, struct timespec *check,
		  struct timespec *boost)
{
	if (start != NULL && parse != NULL) {
		ulong n = ns2us(subts(start, parse));
		info(4, "Loop Times:  parsing: %lu us; ", n);
		stats.cur_parse_time = n;
		if (n > stats.max_parse_time)
			stats.max_parse_time = n;
	}
	if (parse != NULL && apply != NULL) {
		ulong n = ns2us(subts(parse, apply));
		info(4, "applying: %lu us; ", n);
		stats.cur_apply_time = n;
		if (n > stats.max_apply_time)
			stats.max_apply_time = n;
	}
	if (apply != NULL && check != NULL) {
		ulong n = ns2us(subts(parse, check));
		info(4, "stall check: %lu us; ", n);
		stats.cur_stall_check = n;
		if (n > stats.max_stall_check)
			stats.max_stall_check = n;
	}
	if (check != NULL && boost != NULL) {
		ulong n = ns2us(subts(check, boost));
		info(4, "boosting: %lu us; ", n);
		stats.cur_boost_check = n;
		if (n > stats.max_boost_check)
			stats.max_boost_check = n;
	}
	if (start != NULL && boost != NULL) {
		ulong n = ns2us(subts(start, boost));
		info(4, "total: %lu us", n);
		stats.cur_loop_time = n;
		if (n > stats.max_loop_time)
			stats.max_loop_time = n;
	}
	info(3, "\n");
}

void process_stats(void)
{
	stats.watching = num_tasks_in_lists(watching);
	stats.boosting = num_tasks_in_lists(boosting);
	
	show_summary();
}
