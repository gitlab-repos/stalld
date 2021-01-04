/*
 * Routines for manipulating task information and lists of tasks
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
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>
#include <linux/sched.h>
#include <sys/file.h>

#include "stalld.h"

/*
 * Task Manipulation Routines
 */

/*
 * allocate a task structure
 */
struct task_info *alloc_task(void)
{
	struct task_info *t = malloc(sizeof(struct task_info));

	if (t != NULL) {
		memset(t, 0, sizeof(struct task_info));
		t->next = t->prev = t;
	}
	return t;
}

/* 
 * free a task structure
 */
void free_task(struct task_info *task)
{
	check_task(task);
	if (task != NULL) {
		memset(task, 0, sizeof(struct task_info));
		free(task);
	}
}

/*
 * allocate an array of size(n) task_list structures
 */
struct task_list *alloc_task_list_array(int n)
{
	int i;
	struct task_list *t = malloc(sizeof(struct task_list) * n);

	if (t != NULL)
		memset(t, 0, sizeof(struct task_list) * n);
	for (i = 0; i < n; i++)
		t[i].cpu = i;
	return t;
}

/*
 * debugging function to validate the values
 * and state of a list
 * FIXME: modify this to be conditionally compiled out when
 *        building for production
 */
void check_list(struct task_list *list)
{
	if (list == NULL) {
		warn("check_list: called with NULL list pointer!\n");
		abort();
	}
	if (list->head && list->num_tasks == 0) {
		warn("check_list: invalid list %s: non-null head and zero num_tasks\n", list->name);
		abort();
	}
	if (list->num_tasks && list->head == NULL) {
		warn("check_list: invalid list %s: non-zero num_tasks and null head\n", list->name);
		abort();
	}
}		

void check_task(struct task_info *task)
{
	if (task == NULL) {
		warn("check_task: called with NULL task pointer!\n");
		abort();
	}
	if (task->pid == 0) {
		warn("check_task: called with zero pid!\n");
		abort();
	}
	if (task->next == NULL) {
		warn("check_task: called with NULL next pointer (pid: %d)\n", task->pid);
		abort();
	}
	if (task->prev == NULL) {
		warn("check_task: called with NULL prev pointer (pid: %d)\n", task->pid);
		abort();
	}
}

/*
 * add a task to the tail of a list
 */
void add_task_to_list(struct task_list *list, struct task_info *task)
{
	struct task_info *head;

	check_list(list);
	check_task(task);
	
	/*
	 * check to ensure that we don't do duplicate adds
	 */
	if (find_pid(list, task->pid)) {
		warn("add_task_to_list: duplicate add attempt for %s(%s) on %s\n",
		     task->comm, task->pid, list->name);
		free_task(task);
	}

	/* 
	 * if the list is empty
	 * set the head pointer and count
	 */
	head = get_list_head(list);
	if (head == NULL) {
		set_list_head(list, task);
	}
	else {
		/*
		 * add task to the tail
		 */
		/* setup the new tasks pointers first */
		task->next = head;
		task->prev = head->prev;
		/* old tail task next points to task */
		head->prev->next = task;
		/* heads previous points to task */
		head->prev = task;
	}
	inc_list_count(list);
	info(3, "add_task_to_list: added task %s(%d) to list %s[%d]\n",
	     task->comm, task->pid, list->name, list->cpu);
}


void unlink_task_from_list(struct task_list *list, struct task_info *task)
{
	check_list(list);
	check_task(task);

	if (list_is_empty(list)) {
		warn("unlink_task_from_list: attemping to remove pid %d from empty list\n", task->pid);
		return;
	}
	/* fix up the list pointers */
	task->next->prev = task->prev;
	task->prev->next = task->next;
	/* now make task point to itself */
	task->next = task->prev = task;
	dec_list_count(list);
	if (list_is_empty(list))
		init_list_head(list);
	info(4, "unlink_task_from_list: unlinked task %s (%d) from list %s[%d]\n",
	     task->comm, task->pid, list->name, list->cpu);
}

/*
 * remove the task containing 'pid' from the list
 * and return the removed task structure
 */

struct task_info *remove_pid_from_list(struct task_list *list, int pid)
{
	struct task_info *head;
	struct task_info *t;

	check_list(list);
	assert(pid);

	if (list_is_empty(list))
		return NULL;

	t = head = get_list_head(list);
	do {
		if (t->pid == pid) {
			/* 
			 * if we're removing the head of a list then make
			 * sure we update the head pointer in the task_list
			 * (if it's a list of one then dec_list_head() will
			 *  ensure that it's set to null)
			 */
			if (t == head)
				set_list_head(list, t->next);
			unlink_task_from_list(list, t);
			info(3, "remove_pid_from_list: removed pid %d (%s) from %s[%d]\n",
			     t->pid, t->comm, list->name, list->cpu);
			return t;
		}
		t = t->next;
	} while (t != head);
	return NULL;
}

/*
 * if task is in list, remove it from the list and return it
 * otherwise return NULL
 */
struct task_info *remove_task_from_list(struct task_list *list, struct task_info *task)
{
	struct task_info *t;
	struct task_info *head;

	check_list(list);
	check_task(task);

	if (list_is_empty(list))
		return NULL;
	
	t = head = get_list_head(list);
	do {
		if (t == task) {
			if (t == head)
				set_list_head(list, t->next);
			unlink_task_from_list(list, t);
			info(3, "remove_task_from_list: removed task %s (%d) from %s[%d]\n",
			     t->comm, t->pid, list->name, list->cpu);
			return t;
		}
		t = t->next;
	} while (t != head);
	return NULL;
}

/*
 * remove the task at the head of the list and return it
 */

struct task_info *remove_head_from_list(struct task_list *list)
{
	struct task_info *t;

	check_list(list);
 
	t = get_list_head(list);
	if (t == NULL)
		return NULL;
	check_task(t);
	set_list_head(list, t->next);
	unlink_task_from_list(list, t);
	info(3, "remove_head_from_list: removed task %s (%d) from list %s[%d]\n",
	     t->comm, t->pid, list->name, list->cpu);
	return t;
}

/*
 * search list for pid and return a pointer
 * to the task structure or NULL if not found
 * no modification to the list
 */
struct task_info *find_pid(struct task_list *list, int pid)
{
	struct task_info *t;

	check_list(list);
	
	t = get_list_head(list);
	if (t == NULL)
		return NULL;
	assert(pid);
	
	do {
		if (t->pid == pid)
			return t;
		t = t->next;
	} while (t && t != get_list_head(list));
	return NULL;
}

	
/*
 * move task containing pid from src list to dst list
 */
void move_task_to_list(struct task_list *src, struct task_list *dst, struct task_info *task)
{
	struct task_info *t;

	check_list(src);
	check_list(dst);
	check_task(task);
	
	if ((t = remove_task_from_list(src, task)))
		add_task_to_list(dst, t);
	info(3, "move_task_to_list: moved task %s (%d) from %s[%d] to %s[%d]\n",
	     task->comm, task->pid, src->name, src->cpu, dst->name, dst->cpu);
}

/*
 * free an entire list
 */
void free_task_list(struct task_list *list)
{
	struct task_info *t;

	check_list(list);
	
	if (list_is_empty(list))
		return;

	info(3, "free_task_list: freeing list %s[%d] (%d tasks)\n",
	     list->name, list->cpu, get_list_count(list));
	t = remove_head_from_list(list);
	while(t){
		free_task(t);
		t = remove_head_from_list(list);
	}	
	init_list_head(list);
}

/* 
 * return true if a task is stalled 
*/
boolean task_is_stalled(struct task_info *task)
{
	long delta;
	
	check_task(task);
	
	if (task == NULL)
		return false;

	delta = get_task_wait(task, time(NULL));
	if (delta >= config_starving_threshold) {
		info(1, "task %d (%s) has starved for %ld seconds (threshold: %d)\n",
		     task->pid, task->comm, delta, config_starving_threshold);
		return true;
	}
	return false;
}

/*
 * count all the tasks pointed to by all the cpu-specific
 * task lists
 */
ulong num_tasks_in_lists(struct task_list *list)
{
	int i;
	ulong total = 0;
	
	for (i = 0; i < config_nr_cpus; i++)
		if (should_monitor(i))
			total += get_list_count(&list[i]);
	return total;
}

/* 
 * check to see if the boost period for a task is complete 
 */
boolean task_finished_boosting(struct task_info *task)
{
	check_task(task);
	if (task == NULL)
		return false;
	if (task->boosting == false) {
		warn("task_finished_boosting: called on task with boosting not set: %s (%d)\n",
			task->comm, task->pid);
		return true;
	}
	return (time(NULL) - task->since) > config_boost_duration;
}

/*
 * start the boost sequence for a cpu list
 * note that we only boost one task (the head) of a cpu list
 */
int boost_task(struct task_list *boost_list)
{
	int retval;
	struct sched_attr attr;
	struct task_info *task;
	
	check_list(boost_list);
	
retry:
	task = get_list_head(boost_list);

	if (task_exists(task) == false) {
		struct task_info *tmp = remove_task_from_list(boost_list, task);
		free_task(tmp);
		if (list_is_empty(boost_list))
			return 0;
		goto retry;
	}

	/*
	 * ok to be called if the head of the list is already boosting
	 */
	if (task->boosting) 
		return 0;
		
	/*
	 * mark the start time of the boost
	 */
	task->since = time(NULL);
	
	/* 
	 * save the current scheduling attributes so we can 
	 * restore them after boosting is done
	 */
	retval = sched_getattr(task->pid, &task->attr, sizeof(struct sched_attr), 0);
	if (retval < 0) {
		warn("boost_task: failed to save attributes for pid %d\n", task->pid);
		return retval;
	}

	/* 
	 * now boost the task 
	 */
	memset(&attr, 0, sizeof(struct sched_attr));
	attr.size = sizeof(struct sched_attr);
	attr.sched_policy = SCHED_DEADLINE;
	attr.sched_runtime = config_dl_runtime;
	attr.sched_period = config_dl_period;
	attr.sched_deadline = config_dl_period;
	log_msg("boosting task %s (pid: %d) on cpu%d\n", task->comm, task->pid, boost_list->cpu);
	retval = sched_setattr(task->pid, &attr, 0);
	if (retval < 0) {
		warn("boost_task: failed to boost pid %d: %s\n", task->pid, strerror(errno));
		return retval;
	}
	task->boosting = true;
	stats.boosting++;
	return retval;
}

/*
 * restore a boosted task to its previous scheduling policy
 * (this stops the boost)
 */
void deboost_task(struct task_list *boost_list)
{
	int retval;
	struct task_info *task;
	
	check_list(boost_list);

	task = remove_head_from_list(boost_list);

	if (task == NULL)
		return;
	
	if (task->boosting == false) {
		warn("deboost_task: trying to deboost a task not boosting: %s (%d)\n",
		     task->comm, task->pid);
		abort();
	}

	log_msg ("task %s(pid:%d) completed boost on cpu%d, restoring policy\n",
		 task->comm, task->pid, boost_list->cpu);

	stats.total_boosts++;
	stats.boosting--;
	if (task_exists(task)) {
		retval = sched_setattr(task->pid, &task->attr, 0);
		if (retval < 0)
			warn("deboost_task: failed to restore policy for pid: %d: %s on cpu%d\n",
			     task->pid, strerror(errno), boost_list->cpu);
		info(2, "deboost_task: %s (%d) finished boosting on cpu%d\n",
		     task->comm, task->pid, boost_list->cpu);
	}
	else {
		info(2, "deboost_task: dead task %s (%d) on boosting[%d]\n",
		     task->comm, task->pid, boost_list->cpu);
	}		
	free_task(task);
}

boolean task_exists(struct task_info *task)
{
	char buffer[256];
	struct stat statbuf;

	check_task(task);

	sprintf(buffer, "/proc/%d/cmdline", task->pid);
	if (stat(buffer, &statbuf) == -1)
		return false;
	return true;
}

/*
 * traverse the watching structure, looking for the 
 * task that would hit he stall threshold first
 * return NULL if there are no tasks being watched
 */
struct task_info *find_soonest_boost(void)
{
	int cpu;
	struct task_info *t, *head;
	struct task_info *soonest = NULL;

	for (cpu = 0; cpu < config_nr_cpus; cpu++) {
		if (should_monitor(cpu) == false)
			continue;
		if (list_is_empty(&watching[cpu]))
			continue;
		check_list(&watching[cpu]);
		t = head = get_list_head(&watching[cpu]);
		do {
			if (soonest == NULL || (t->since < soonest->since))
				soonest = t;
			t = t->next;
		} while (t != head);
	}
	return soonest;
}
