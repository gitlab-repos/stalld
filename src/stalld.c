/*
 * stalld: starvation detection and avoidance (with bounds).
 *
 * This program was born after Daniel and Juri started debugging once again
 * problems caused kernel threads starving due to busy-loop sched FIFO threads.
 *
 * The idea is simple: after detecting a thread starving on a given CPU for a
 * given period, this thread will receive a "bounded" chance to run, using
 * SCHED_DEADLINE. In this way, the starving thread is able to make progress
 * causing a bounded Operating System noise (OS Noise).
 *
 * SPDX-License-Identifier: GPL-2.0
 *
 * Copyright (C) 2020 Red Hat Inc, Daniel Bristot de Oliveira <bristot@redhat.com>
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
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>
#include <linux/sched.h>
#include <sys/file.h>

#include "stalld.h"

/*
 * logging.
 */
int config_verbose = 0;
int config_write_kmesg = 0;
int config_log_syslog = 1;
int config_log_only = 0;
int config_foreground = 0;

/*
 * boost parameters (time in nanoseconds).
 */
unsigned long config_dl_period  = 1000000000;
unsigned long config_dl_runtime = 20000;

/*
 * control loop (time in seconds)
 */
long config_starving_threshold = 60;
long config_boost_duration = 3;

/*
 * XXX: Make it a cpu mask, lazy Daniel!
 */
int config_monitor_all_cpus = 1;
char *config_monitored_cpus;
/*
 * the number of configured (not online!) cpus
 */
int config_nr_cpus;

/*
 * Max known to be enough sched_debug buffer size. It increases if the
 * file gets larger.
 */
int config_buffer_size = BUFFER_SIZE;

/*
 * auto-detected task format from /proc/sched_debug
 */
task_format_t config_task_format;

/*
 * variable to indicate if stalld is running or
 * shutting down
 */
int running = 1;

/*
 * array of cpus that have lists of threads
 */
struct task_info **boosting;   /* threads to be boosted */
struct task_info **watching;   /* threads being tracked for stalls */
struct task_info **updating;   /* threads from /proc/sched_debug */


/*
 * timestamps for tracking how long processing takes
 */
struct timespec start_time;
struct timespec parsing_time;
struct timespec check_time;
struct timespec boost_time;
struct timespec end_time;

/*
 * check the boosting list for threads that have
 * completed their boost cycle. Any that are done
 * are restored to original policy, removed from the list
 * and freed. 
 * If we free a task, check to see if another on the same
 * cpu needs boosting and if so, boost it.
 */
void check_boost_complete(void)
{
	int cpu;
	time_t now = time(0);
	struct task_info *t;
	
	for (cpu = 0; cpu < config_nr_cpus; cpu++) {
		if (boosting[cpu] == NULL)
			continue;
		t = boosting[cpu];
		/*
		 * if the thread has completed it's boost duration then
		 * remove it from the boosting list and restore the
		 * previous scheduling policy
		 */
		if ((now - t->since) >= config_boost_duration) {
  			boosting[cpu] = t->next;
			restore_policy(t);
			free_task(t);
			/* if we still have tasks to boost, start the next */
			if (boosting[cpu] != NULL)
				boost_task(boosting[cpu]);
		}
	}
}

void init_buffers(void)
{
	/*
	 * allocate vectors of task_info pointers to hold
	 * tasks in various states. the vector is indexed
	 * by the cpu number where the tasks reside
	 */
	watching = malloc(sizeof(struct task_info *) * config_nr_cpus);
	if (watching == NULL)
		die("unable to malloc 'watching' arrary\n");
	memset(watching, 0, sizeof(struct task_info *) * config_nr_cpus);
	boosting = malloc(sizeof(struct task_info *) * config_nr_cpus);
	if (boosting == NULL)
		die("unable to malloc 'boosting' arrary\n");
	memset(boosting, 0, sizeof(struct task_info *) * config_nr_cpus);
	updating = malloc(sizeof(struct task_info *) * config_nr_cpus);
	if (updating == NULL)
		die("unable to malloc 'updating' arrary\n");
	memset(updating, 0, sizeof(struct task_info *) * config_nr_cpus);

	/* allocate parser memory */
	init_parser_buffers();
}
	

/*
 * this is use to  wait for the next update period
 */
void wait_for_next_period (void)
{
	sched_yield();

	// FIXME! This is for initial debugging only!
//	sleep(5);
}

/*
 * set stalld policy to sched_deadline
 */
void set_work_policy(void)
{
	struct sched_attr attr;
	int retval;
	
	memset(&attr, 0, sizeof(struct sched_attr));

	attr.size = sizeof(struct sched_attr);
	attr.sched_policy = SCHED_DEADLINE;
	attr.sched_period = NSEC_PER_SEC;
	attr.sched_deadline = attr.sched_period;
	attr.sched_runtime = attr.sched_period / 4;

	retval = sched_setattr(0, &attr, 0);
	if (retval < 0)
		die("setting stalld policy to deadline failed: %s\n",
		    strerror(errno));
	info("policy set to deadline\n");
}

void apply_task_updates(struct task_info *watching, struct task_info *updates)
{
	struct task_info *tw, *tu, *tmp;

	tu = updates;
	while (tu) {
		tw = find_task(tu, watching);
		if (tw == NULL) {
			tu->since = time(NULL);
			append_task_to_list(tu, watching);
		}
		else
			tw->ctxsw = tu->ctxsw;
		tmp = tu->next;
		free_task(tu);
		tu = tmp;
	}
}
		
/*
 * update the watching list with the updates, then
 * see if any task has crossed the starving threshold
 * and move it to the boost list if so
 */
void check_for_stall(void)
{
	int cpu;
	struct task_info *tu, *tw;
	struct task_info *prev;

	for (cpu = 0; cpu < config_nr_cpus; cpu++) {
	tu = updating[cpu];
		tw = watching[cpu];
		/*
		 * if there are no tasks in the update
		 * list then clean up
		 */
		if (tu == NULL) {
			/*
			 * both lists null, move on
			 */
			if (tw == NULL)
				continue;
			/*
			 * there are tasks in the watch list
			 * but no tasks in the update list, meaning
			 * the watched tasks have run, so free the
			 * watch list
			 */
			free_task_list(tw);
			watching[cpu] = NULL;
			continue;
		}
		/*
		 * at this point we know there are updates
		 * if there are tasks in the watch list, check
		 * to ensure that they have an update; if not
		 * then delete them from the watch list
		 */
		if (tw != NULL) {
			struct task_info *t = tw;
			prev = NULL;
			while(t) {
				if (find_task(t, tu) == NULL) {
					struct task_info *tmp = t->next;
					if (prev == NULL)
						tw = watching[cpu] = tmp;
					else
						prev->next = tmp;
					free_task(t);
					t = tmp;
				}
				prev = t;
				t = t->next;
			}
		}
		/*
		 * we've removed anything from the watch list that doesn't
		 * have an update. Now apply the update
		 */
		apply_task_updates(tw, tu);
		updating[cpu] = NULL;
	}
	
	/*
	 * all updates applied so now see if anthing has crossed
	 * the stall threshold
	 */
	for (cpu = 0;  cpu < config_nr_cpus; cpu++) {
		tw = watching[cpu];
		prev = NULL;
		while(tw) {
			if ((time(NULL) - tw->since) > config_starving_threshold) {
				if (prev == NULL)
					watching[cpu] = tw = tw->next;
				else
					prev->next = tw->next;
				tw->next = NULL;
				/*
				 * if there was nothing on the boost list add the task
				 * and start its boost
				 */
				if (boosting[cpu] == NULL) {
					boosting[cpu] = tw;
					boost_task(tw);
				}
				else
					append_task_to_list(tw, boosting[cpu]);
			}
			prev = tw;
			tw = tw->next;
		}
	}
}

int main(int argc, char **argv)
{
	int nwaiting;
	
	/*
	 * handle the command line arguments
	 */
	parse_args(argc, argv);

	/*
	 * need to turn off RT throttling so that
	 * SCHED_DEADLINE will function
	 */
	if(!config_log_only)
		turn_off_rt_throttling();

	/* 
	 * find out how many cpus are configured
	 * (note this is the max number of cpus, not
	 * the number online at any particular time)
	 */
	config_nr_cpus = sysconf(_SC_NPROCESSORS_CONF);
	if (config_nr_cpus < 1)
		die("Can not calculate number of CPUS\n");

	/*
	 * do initial memory allocations
	 */
	init_buffers();
	
	if (config_log_syslog)
		openlog("stalld", 0, LOG_DAEMON);

	/*
	 * detect if we're using the old or new format
	 * for /proc/sched_debug output
	 */
	config_task_format = detect_task_format();

	setup_signal_handling();

	if (!config_foreground)
		deamonize();

	write_pidfile();

	/*
	 * set scheduling policy
	 */
	set_work_policy();

	/*
	 * work loop
	 */
	while (running) {
		/* 
		 * if the get update fails then
		 * skip the checks and just yield to
		 * the next period
		 */
		
		timestamp(&start_time);
		if ((nwaiting = get_update())) {
			timestamp(&parsing_time);
			/* 
			 * now check for any stalled threads from the update
			 * see if any of the threads we are watching need boosting
			 */
			check_for_stall();
			timestamp(&check_time);
			/*
			 * see if anything being boosted has finished
			 * its boost cycle
			 */
			check_boost_complete();
			timestamp(&boost_time);

			/* display time vals */
			if (config_verbose) {
				info("%d waiting threads: ", nwaiting);
				show_timing(&start_time, &parsing_time, &check_time, &boost_time);
			}
		}
		else {
			info("no waiting threads:");
			timestamp(&parsing_time);
			show_timing(&start_time, &parsing_time, NULL, NULL);
		}

		/*
		 * yield for the next period
		 */
		wait_for_next_period();
	}

	if (config_log_syslog)
		closelog();

	exit(0);
}
