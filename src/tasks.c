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

struct task_info *alloc_task(void)
{
	struct task_info *t = malloc(sizeof(struct task_info));

	if (t != NULL)
		memset(t, 0, sizeof(struct task_info));
	return t;
}

void free_task(struct task_info *t)
{
	if (t != NULL) {
		memset(t, 0, sizeof(struct task_info));
		free(t);
	}
}


void add_to_task_list(struct task_info **list, int cpu, struct task_info *task)
{
	struct task_info *tp = list[cpu];

	if (tp == NULL) {
		list[cpu] = task;
		return;
	}
	while(tp->next)
		tp = tp->next;
	tp->next = task;
	task->next = NULL;
}
	
int boost_task(struct task_info *task)
{
	int retval;
	struct sched_attr attr;

	if (task == NULL) {
		warn("boost_task: attempting to boost empty task\n");
		return -1;
	}

	/* get the current scheduling attributes */
	retval = sched_getattr(task->pid, &task->attr, sizeof(struct sched_attr), 0);
	if (retval < 0) {
		warn("boost_task: failed to get attributes for pid %d\n", task->pid);
		return retval;
	}

	/* now boost the task */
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
