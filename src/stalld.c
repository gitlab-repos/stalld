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
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>
#include <linux/sched.h>
#include <sys/file.h>

#include "stalld.h"

/*
 * version string
 */
const char version[] = VERSION;

/*
 * logging.
 */
int config_verbose = 0;
int config_write_kmesg = 0;
int config_log_syslog = 1;
int config_log_only = 0;
int config_foreground = 0;

/*
 * stalld sched_deadline parameters
 */
unsigned long config_stalld_period = 	NSEC_PER_SEC; /* one second */
unsigned long config_stalld_duration =	NSEC_PER_SEC; /* same as period */
unsigned long config_stalld_runtime =	NSEC_PER_SEC / 10; /* 1/10 second */

/*
 * boost parameters (time in nanoseconds).
 */
unsigned long config_dl_period  = NSEC_PER_SEC;	/* one second */
unsigned long config_dl_runtime = 20000; 	/* 20 microseconds */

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
boolean running = true;

/*
 * array of cpus that have lists of threads
 */
struct task_list *boosting;   /* threads to be boosted */
struct task_list *watching;   /* threads being tracked for stalls */
struct task_list *updating;   /* threads from /proc/sched_debug */


/*
 * run statistics
 */
boolean config_running_stats = false;
struct statistics stats;

/*
 * timestamps for tracking how long processing takes
 */
struct timespec start_time;
struct timespec parsing_time;
struct timespec apply_time;
struct timespec check_time;
struct timespec boost_time;

/*
 * check the boosting list for threads that have
 * completed their boost cycle. Any that are done
 * are restored to original policy, removed from the list
 * and freed. 
 * If we free a task, check to see if another on the same
 * cpu needs boosting and if so, boost it.
 */
static void check_boost_complete(void)
{
	int cpu;
	struct task_list *boost;
	
	for (cpu = 0; cpu < config_nr_cpus; cpu++) {

		if (should_monitor(cpu) == false)
			continue;

		boost = &boosting[cpu];
		if (list_is_empty(boost))
			continue;

		/*
		 * if the thread has completed it's boost duration then
		 * remove it from the boosting list and restore the
		 * previous scheduling policy
		 */
		if (task_finished_boosting(get_list_head(boost))) {
			deboost_task(boost);
			/* if we still have tasks to boost, start the next */
			if (list_has_tasks(boost))
				boost_task(boost);
		}
	}
}

static const char *watchname = "watching";
static const char *boostname = "boosting";
static const char *updatename = "updating";

static void init_buffers(void)
{
	int i;
	boolean mon;
	/*
	 * allocate vectors of task_info pointers to hold
	 * tasks in various states. the vector is indexed
	 * by the cpu number where the tasks reside
	 */
	watching = malloc(sizeof(struct task_list) * config_nr_cpus);
	if (watching == NULL)
		die("unable to malloc 'watching' arrary\n");
	memset(watching, 0, sizeof(struct task_list) * config_nr_cpus);
	boosting = malloc(sizeof(struct task_list) * config_nr_cpus);
	if (boosting == NULL)
		die("unable to malloc 'boosting' arrary\n");
	memset(boosting, 0, sizeof(struct task_list) * config_nr_cpus);
	updating = malloc(sizeof(struct task_list) * config_nr_cpus);
	if (updating == NULL)
		die("unable to malloc 'updating' arrary\n");
	memset(updating, 0, sizeof(struct task_list) * config_nr_cpus);

	for(i = 0; i < config_nr_cpus; i++) {
		mon = should_monitor(i);
		watching[i].name = watchname;
		watching[i].cpu = i;
		watching[i].monitoring = mon;
		updating[i].name = updatename;
		updating[i].cpu = i;
		updating[i].monitoring = mon;
		boosting[i].name = boostname;
		boosting[i].cpu = i;
		boosting[i].monitoring = mon;
	}
	/* allocate parser memory */
	init_parser_buffers();
}
	

/*
 * this is use to  wait for the next update period
 */
static void wait_for_next_period (void)
{
	sched_yield();
}

/*
 * set stalld policy to sched_deadline
 */
static void set_work_policy(void)
{
	struct sched_attr attr;
	int retval;
	
	memset(&attr, 0, sizeof(struct sched_attr));

	attr.size = sizeof(struct sched_attr);
	attr.sched_policy = 	SCHED_DEADLINE;
	attr.sched_period = 	config_stalld_period;
	attr.sched_deadline = 	config_stalld_duration;
	attr.sched_runtime = 	config_stalld_runtime;

 	retval = sched_setattr(0, &attr, 0);
	if (retval < 0)
		die("setting stalld policy to deadline failed: %s\n",
		    strerror(errno));
	info(1, "policy set to deadline\n");
}

static void apply_cpu_updates(struct task_list *watch, struct task_list *update)
{
	int cpu;
	struct task_info *tw, *tu;
	struct task_list *boost;

	check_list(watch);
	check_list(update);

	if (list_is_empty(update))
		return;

	if (update->monitoring == false) {
		warn("apply_cpu_updates: attempting updates on unmonitored cpu%d\n", update->cpu);
		free_task_list(update);
		return;
	}

	tu = get_list_head(update);
	if (tu == NULL) {
		warn("apply_cpu_updates: NULL list head from (suppopsedly) non-empty list for cpu%d\n",
		     update->cpu);
		check_list(update);
		return;
	}

	cpu = update->cpu;
	boost = &boosting[cpu];
	check_list(boost);

	info(2, "apply_cpu_update: %d updates for watching[%d]\n",
	     get_list_count(update), update->cpu);

	while(list_has_tasks(update)) {
		tu = remove_head_from_list(update);
		if (tu == NULL)
			die("apply_cpu_updates: NULL task from non-empty update list!\n");
		check_task(tu);
		check_list(update);

		/*
		 * if we have an updated for something that is already
		 * on the boost list, discard the update
		 */
		if (find_pid(boost, tu->pid)) {
			free_task(tu);
			continue;
		}
		tw = find_pid(watch, tu->pid);

		/* 
		 * if pid is not in the watching list, put it there
		 */
		if (tw == NULL) {
			tu->since = time(NULL);
			add_task_to_list(watch, tu);
			info(2, "added task %s (%d) to watching[%d]\n",
			     tu->comm, tu->pid, watch->cpu);
			continue;
		}
		/*
		 * if the update task has more context switches
		 * than the watched task entry, then it has run
		 * since being placed on the watch list and 
		 * is not stalled. Remove them both
		 */
		if (tu->ctxsw > tw->ctxsw) {
			tw = remove_task_from_list(watch, tw);
			info(2, "removed task %s (%d) from watching[%d] (ctxsw)\n",
			     tw->comm, tw->pid, watch->cpu);
			free_task(tw);
			free_task(tu);
			check_list(watch);
			continue;
		}
		info(2, "updated task %s (%d) on watching[%d]\n",
		     tw->comm, tw->pid, watch->cpu);
		free_task(tu);
	}
	/*
	 * FIXME: in production we may want to just log a warning here and free the list
	 * to keep running and prevent memory leak
	 */
	if (list_has_tasks(update)) {
		warn("apply_cpu_updates: leaving with tasks on the update list for cpu%d\n",
		     update->cpu);
		abort();
	}
}

/*
 * update the watching list with the updates
 */		
static void apply_updates(int num_updates)
{
	int cpu;
	struct task_list *update, *watch;

	if (num_updates == 0)
		return;
	/*
	 * if there are updates, loop through the cpu list
	 * and apply them to the watching list
	 */
	for (cpu = 0; cpu < config_nr_cpus; cpu++) {

		if (should_monitor(cpu) == false) {
			free_task_list(&updating[cpu]);
			continue;
		}

		update = &updating[cpu];
		check_list(update);

		watch = &watching[cpu];
		check_list(watch);

		/*
		 * if there are no tasks in the update
		 * list then clean up
		 */
		if (list_is_empty(update)) {
			/*
			 * if both lists are null, move on
			 */
			if (list_is_empty(watch))
				continue;
			/*
			 * if there are tasks in the watch list
			 * but no tasks in the update list, that means
			 * the watched tasks have run, so free the
			 * watch list
			 */
			info(2, "apply_updates: no updates, clearing watching[%d]\n", watch->cpu);
			free_task_list(watch);
			continue;
		}
		/*
		 * at this point we have tasks in the update list
		 * if there are tasks in the watch list, check
		 * each one to ensure that they have an update; if not
		 * then delete them from the watch list
		 */
		if (list_has_tasks(watch)) {
			struct task_info *tw = get_list_head(watch);
			struct task_info *next = tw->next;
			int pid;
			int count=0, ntasks = get_list_count(watch);
			for (count = 0; count < ntasks; count++) {
				pid = tw->pid;
				/* 
				 * if this task from the watch list does
				 * not have a match in the update list then
				 * it must have run, so remove it from the watch list
				 */
				if (find_pid(update, pid) == NULL) {
					struct task_info *tmp = remove_pid_from_list(watch, pid);
					info(2, "apply_updates: removed task %s from watching[%d] (no update)\n",
					     tmp->comm, cpu);
					free_task(tmp);
				}
				tw = next;
				next = tw->next;
			}
		}
		check_list(watch);

		/*
		 * we've removed anything from the watch list that doesn't
		 * have an update. Now apply the update for this cpu
		 */
		apply_cpu_updates(watch, update);
		free_task_list(update);
	}
}

/*
 * see if any task has crossed the starving threshold
 * and move it to the boost list if so
 */
static void check_for_stall(void)
{
	int cpu;
	struct task_info *tw;
	struct task_list *watch;
	
	/*
	 * all updates applied so now see if anthing has crossed
	 * the stall threshold
	 */
	for (cpu = 0;  cpu < config_nr_cpus; cpu++) {

		if (should_monitor(cpu) == false)
			continue;
		if (list_has_tasks(&watching[cpu]) == false)
			continue;
		watch = &watching[cpu];
		tw = get_list_head(watch);
		do {
			/* 
			 * everywhere else we can ignore the
			 * potential race of a task exit, but
			 * here we have to check because we might
			 * actually act on a task and try to boost it
			 */
			if (task_exists(tw) == false) {
				struct task_info *next = tw->next;
				if (next == tw)
					next = NULL;
				tw = remove_task_from_list(watch, tw);
				info(2, "check_for_stall: removed dead task from %s[%d]: %s (%d)\n",
				     watch->name, watch->cpu, tw->comm, tw->pid);
				free_task(tw);
				tw = next;
				continue;
			}
			/*
			 * if this task has passed the stall threshold, move it
			 * to the boost list. If it's the only one on the list
			 * then go ahead and boost it.
			 */
			if (task_is_stalled(tw)) {
				struct task_list *boost = &boosting[cpu];
				struct task_info *tmp = tw;
				tw = tw->next;
				if (tw == tmp)
					tw = NULL;
				move_task_to_list(watch, boost, tmp);
				info(2, "check_for_stall: %s (%d) is stalled, moved to %s[%d] list\n",
				     tmp->comm, tmp->pid, boost->name, boost->cpu);
				/*
				 * if we added the first task to the boost
				 * list, then go ahead and boost it
				 */
				if (get_list_count(boost) == 1)
					boost_task(boost);
				continue;
			}
			tw = tw->next;
		} while(tw && tw != get_list_head(watch));
	}
}

int main(int argc, char **argv)
{
	int nupdates;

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

	if (config_running_stats)
		rstat_setup();

	write_pidfile();

	/*
	 * set scheduling policy
	 */
	set_work_policy();

	/*
	 * log a message that we're up and running
	 */
	log_msg("version %s starting\n", version);
	stats.start = time(NULL);

	/*
	 * work loop
	 */
	while (running) {
		/* mark the loop start time */
		timestamp(&start_time);
		info(1, "===========> starting update loop\n");

		/* 
		 * read the contents of /proc/sched_debug
		 * and create a list of runnable tasks
		 */
		nupdates = get_update();
		info(1, "%d tasks runnable in sched_debug\n", nupdates);
		timestamp(&parsing_time);

		/*
		 * apply the updates to the watch list
		 */
		 apply_updates(nupdates);
		 timestamp(&apply_time);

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

		update_times(&start_time, &parsing_time, &apply_time, &check_time, &boost_time);
		process_stats();

		info(1, "-----------> end update loop\n");

		/*
		 * yield for the next period
		 */
		wait_for_next_period();
	}

	if (config_log_syslog)
		closelog();

	exit(0);
}
