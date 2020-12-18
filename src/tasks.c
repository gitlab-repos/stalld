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
void free_task(struct task_info *t)
{
	if (t != NULL) {
		memset(t, 0, sizeof(struct task_info));
		free(t);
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

void add_task_to_list(struct task_list *list, struct task_info *task)
{
	struct task_info *tp = get_list_head(list);

	/* 
	 * if the list is empty
	 * set the head pointer and count
	 */
	if (tp == NULL) {
		list->head = task;
		list->num_tasks = 1;
	}
	else {
		/*
		 * add task to the tail
		 */
		task->next = tp;
		task->prev = tp->prev;
		tp->prev = task;
	}
	info("added task %s(%d) to list %s[%d]\n", task->comm, task->pid, list->name, list->cpu);
}
struct task_info *remove_pid_from_list(struct task_list *list, int pid)
{
	struct task_info *head = get_list_head(list);
	struct task_info *t;

	if (list_has_tasks(list) == false)
		return NULL;

	assert(pid);

	t = head;
	do {
		if (t->pid == pid) {
			if (t != head) {
				t->next->prev = t->prev;
				t->prev->next = t->next;
			}
			else
				set_list_head(list, t->next);
			t->next = t->prev = t;
			list->num_tasks--;
			return t;
		}
		t = t->next;
	} while (t != head);
	return NULL;
}

struct task_info *remove_head_from_list(struct task_list *list)
{
	struct task_info *t = get_list_head(list);

	if (t == NULL)
		return NULL;

	/*
	 * check for the last entry case
	 */
	if (t->next == t->prev) {
		list->head = NULL;
		list->num_tasks = 0;
		return t;
	}
	list->head = t->next;
	list->num_tasks--;
	t->prev->next = t->next;
	t->next->prev = t->prev;
	t->next = t->prev = t;
	return t;
}

/*
 * search list for pid and return a pointer
 * to the task structure or NULL if not found
 */
struct task_info *find_pid(struct task_list *list, int pid)
{
	struct task_info *t = get_list_head(list);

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
void move_task_to_list(struct task_list *src, struct task_list *dst, int pid)
{
	struct task_info *t = remove_pid_from_list(src, pid);

	assert(pid);
	
	if (t)
		add_task_to_list(dst, t);
}

/*
 * free an entire list
 */
void free_task_list(struct task_list *list)
{
	struct task_info *t;

	if (list->num_tasks == 0)
		return;

	t = remove_head_from_list(list);
	while(t){
		free_task(t);
		t = remove_head_from_list(list);
	}	
	init_list_head(list);
}

/* see if a task is stalled */
boolean task_is_stalled(struct task_info *task)
{
	if (task == NULL)
		return false;
	//return (time(NULL) - task->since) > config_starving_threshold;
	if ((time(NULL) - task->since) > config_starving_threshold)
		return true;
	return false;
}

/* check to see if the boost period for a task is complete */
boolean task_finished_boosting(struct task_info *task)
{
	if (task == NULL)
		return false;
	return (time(NULL) - task->since) > config_boost_duration;
}

int boost_task(struct task_info *task)
{
	int retval;
	struct sched_attr attr;

	if (task == NULL) {
		warn("boost_task: attempting to boost empty task\n");
		return -1;
	}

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
	retval = sched_setattr(task->pid, &attr, 0);
	if (retval < 0) {
		warn("boost_task: failed to boost pid %d: %s\n", task->pid, strerror(errno));
		return retval;
	}
	return retval;
}

void restore_policy(struct task_info *task)
{
	int retval;

	retval = sched_setattr(task->pid, &task->attr, 0);
	if (retval < 0)
		warn("restore_policy: failed to restore policy for pid: %d: %s\n", task->pid, strerror(errno));
}

