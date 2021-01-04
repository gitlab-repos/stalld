/*
 * Routines to parse the output of /proc/sched_debug 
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

#define TASK_MARKER	"runnable tasks:"
#define CPU_MARKER	"cpu#"
#define HDREND_MARKER	"-\n"
#define RUNNABLE_TASK	"\n R"

static char *sched_debug_buffer = NULL;
static int sched_debug_buffer_sz = 0;
static char *(*parse_taskline)(char *start, struct task_info **task);

/* forward function declarations */
static char *parse_new_task(char *start, struct task_info **task);
static char *parse_old_task(char *start, struct task_info **task);

/* 
 * initialise the character buffer used to read in the
 * contents of /proc/sched_debug. 
 * Note: this buffer can (and will) grow
 */
void init_parser_buffers(void)
{
	sched_debug_buffer = malloc(BUFFER_SIZE);
	if (sched_debug_buffer == NULL)
		die("cannot allocate initial parser buffer\n");
	sched_debug_buffer_sz = BUFFER_SIZE;
}

/*
 * parsing helpers for skipping whitespace and chars
 */

/*
 * skip non-whitespace characters
 */
static inline char *skipchars(char *str)
{
	if (str == NULL)
		return NULL;
	while (*str && !isspace(*str))
		str++;
	return str;
}

/*
 * skip whitespace characters
 */
static inline char *skipspaces(char *str)
{
	if (str == NULL)
		return NULL;
	while (*str && isspace(*str))
		str++;
	return str;
}

/*
 * skip to the next newline
 */
static inline char *nextline(char *str)
{
	if (str == NULL)
		return NULL;
	// skip until we hit a null or newline
	while(*str && *str != '\n')
		str++;
	return str;
}

/*
 * read the contents of /proc/sched_debug into the internal
 * sched_debug_buffer, growing the buffer if required
 */

static int read_sched_debug(void)
{
	int position = 0;
	int retval;
	int fd;
	/*
	 * read the current state of threads in the system
	 */

	fd = open("/proc/sched_debug", O_RDONLY);

	if (!fd) {
		warn("error opening /proc/sched_debug: %s\n", strerror(errno));
		return -1;
	}
		

	/*
	 * fill up the parsing buffer with the output from reading /proc/sched_debug
	 * note that there's logic to dynamically grow the buffer
	 */
	do {
		retval = read(fd, &sched_debug_buffer[position], sched_debug_buffer_sz - position);
		if (retval < 0) {
			warn("read_sched_debug: error reading /proc/sched_debug: %s\n", strerror(errno));
			goto out_close_fd;
		}

		position += retval;

		/*
		 * if the current position is greater than 75% of the current buffer
		 * size then grow the buffer by doubling its current size
		 */
		if (retval && (position > (sched_debug_buffer_sz * 0.75))) {
			int newsz = sched_debug_buffer_sz * 2;
			char *tmp = realloc(sched_debug_buffer, newsz);
			log_msg("resizing sched_debug_buffer from %d to %d bytes\n", sched_debug_buffer_sz, newsz);
			if (tmp == NULL) {
				warn("unable to realloc sched_debug_buffer to %d bytes\n", newsz);
				errno = ENOMEM;
				return -1;
			}
			sched_debug_buffer = tmp;
			sched_debug_buffer_sz = newsz;
		}

	} while (retval > 0);
	/* 
	 * IMPORTANT: make sure the buffer is null terminated
	 */
	sched_debug_buffer[position-1] = '\0';

out_close_fd:
	close(fd);
	return retval;
}

/*
 * read /proc/sched_debug and figure out if it's old or new format
 * done once so if we fail just exit the program
 * Also sets the parse_taskline function pointer which will be used
 * in the function parse_tasks()
 */
task_format_t detect_task_format(void)
{
	char *ptr;
	task_format_t retval = UNKNOWN_TASK_FORMAT;
	int status;

	status = read_sched_debug();
	if (status < 0)
		die ("failed to read /proc/sched_debug: %s\n", strerror(errno));

	ptr = sched_debug_buffer;
	ptr = strstr(ptr, TASK_MARKER);
	if (ptr == NULL)
		die("detect_task_format: unable to find 'runnable tasks' in buffer, invalid input\n");
	ptr += strlen(TASK_MARKER) + 1;
	ptr = skipspaces(ptr);
	if (strncmp(ptr, "task", 4) == 0) {
		retval = OLD_TASK_FORMAT;
		log_msg("detected old task format\n");
		parse_taskline = parse_old_task;
	}
	else if (strncmp(ptr, "S", 1) == 0) {
		retval = NEW_TASK_FORMAT;
		log_msg("detected new task format\n");
		parse_taskline = parse_new_task;
	}
	return retval;
}

/*
 * Parse the 'new' (or current) task format for /proc/sched_debug and return one task if it's a runnable
 * task and not currently scheduled
 *
 * Example:
 * ' S           task   PID         tree-key  switches  prio     wait-time             sum-exec        sum-sleep'
 * '-----------------------------------------------------------------------------------------------------------'
 * ' I         rcu_gp     3        13.973264         2   100         0.000000         0.004469         0.000000 0 0 /
 */
static char *parse_new_task(char *buffer, struct task_info **t)
{
	struct task_info *task;
	char *start = buffer;
	char *end;
	int comm_size;
	
	if (start == NULL) {
		warn("parse_new_task: called with null buffer pointer\n");
		return NULL;
	}

	/* 
	 * because the new format contains status information, we don't have
	 * to parse all of the listed tasks. Just search for a newline-space-R 
	 * pattern and parse that. If we don't find one just bail
	 */
	start = strstr(start, RUNNABLE_TASK);
	if (start == NULL) {
		*t = NULL;
		return NULL;
	}

	/*
	 * skip past leading spaces
	 */
	start = skipspaces(start);
	if (*start == '\0') {
		*t = NULL;
		return NULL;
	}

	/*
	 * if this isn't a runnable task, skip to the
	 * end of the line and return NULL as task
	 */
	if (start[0] != 'R') {
		*t = NULL;
		return nextline(start);
	}		
	
	/*
	 * task is runnable so alloc a task_info
	 */
	task = alloc_task();
	if (task == NULL) {
		warn("failed to allocate memory for task structure");
		*t = NULL;
		return nextline(start);
	}

	/*
	 * Skip 'R'
	 */
	start = skipchars(start);
	
	/*
	 * skip to the start of the comm field
	 */
	start = skipspaces(start);
	
	/*
	 * find the end of the string
	 */
	end = skipchars(start);
	
	comm_size = end - start;
	
	if (comm_size > COMM_SIZE) {
		warn("comm_size is too large: %d\n", comm_size);
		comm_size = COMM_SIZE;
	}
	
	strncpy(task->comm, start, comm_size);
	
	task->comm[comm_size] = '\0';
	
	/*
	 * go to the end of the task comm
	 */
	start=end;

	/*
	 * handle weird case where we saw whitespace
	 * in the comm field
	 */
	while (*start && !isdigit(*start)) {
		start = skipchars(start);
		start = skipspaces(start);
	}
	if (*start == '\0' || *start == '\n') {
		warn("malformed task with whitespace in name! (%s)\n", buffer);
		free_task(task);
		*t = NULL;
		return start+1;
	}

	task->pid = strtol(start, &end, 10);
	assert(task->pid);
	
	/*
	 * go to the end of the pid
	 */
	start=end;
	
	/*
	 * skip the tree-key
	 */
	start = skipspaces(start);
	start = skipchars(start);
	
	/*
	 * get the context-switch value
	 */
	task->ctxsw = strtol(start, &end, 10);
	start = end;
	
	/*
	 * get the priority (why?)
	 */
	task->prio = strtol(start, &end, 10);
	start = end;
	
	/*
	 * time stamp when we saw this task
	 */
	task->since = time(NULL);
	
	*t = task;
	return nextline(start);
}

/*
 * old format of /proc/sched_debug doesn't contain state information so we have
 * to pick up the pid and then open /proc/<pid>/stat to get the process state.
 */

static boolean is_runnable(int pid)
{
	int fd, retval;
	boolean runnable = false;
	char stat_path[128], stat[512];
	char *ptr;

	if (pid == 0)
		return false;
	retval = snprintf(stat_path, sizeof(stat_path), "/proc/%d/stat", pid);
	if (retval < 0 || retval > sizeof(stat_path)) {
		warn("stat path for task %d too long\n", pid);
		goto out_error;
	}
	fd = open(stat_path, O_RDONLY);
	if (!fd) {
		warn("error opening stat path for task %d\n", pid);
		goto out_error;
	}
	flock(fd, LOCK_SH);
	retval = read(fd, &stat, sizeof(stat));
	if (retval < 0) {
		warn("error reading stat for task %d\n", pid);
		goto out_close_fd;
	}
	if (retval < sizeof(stat))
		stat[retval] = '\0';

	/*
	 * the process state is the third white-space delimited
	 * field in /proc/PID/stat. Skip to there and check what
	 * the value is.
	 */
	ptr = skipchars(stat); // skip first word
	ptr = skipspaces(ptr); // skip spaces
	ptr = skipchars(ptr);  // skip second word
	ptr = skipspaces(ptr); // skip spaces

	switch(*ptr) {
	case 'R':
		runnable = true;
		break;
	case 'S':
	case 'D':
	case 'Z':
 	case 'T':
		break;
	default:
		warn("is_runnable: invalid state(%c) in %s\n", *ptr, stat_path);
	}

out_close_fd:
	flock(fd, LOCK_UN);
	close(fd);
out_error:
	return runnable;
}

/*
 * Example (old format):
 * '            task   PID         tree-key  switches  prio     wait-time             sum-exec        sum-sleep
 * ' ----------------------------------------------------------------------------------------------------------
 * '     watchdog/35   296       -11.731402      4081     0         0.000000        44.052473         0.000000 /
 */
static char *parse_old_task(char *buffer, struct task_info **t)
{
	struct task_info *task;
	char *start = buffer;
	char comm[COMM_SIZE+1];
	int pid, ctxsw, prio;
	int comm_size;
	char *end;

	if (start == NULL) {
		warn("parse_old_task: called with null buffer pointer\n");
		return NULL;
	}

	/*
	 * pick up the comm field
	 */
	start = skipspaces(start);
	if (*start == '\0') {
		*t = NULL;
		return NULL;
	}
	end = skipchars(start);
	comm_size = end - start;
	if (comm_size > COMM_SIZE) {
		warn("comm_size is too large: %d\n", comm_size);
		comm_size = COMM_SIZE;
	}
	strncpy(comm, start, comm_size);
	comm[comm_size] = 0;
	
	/*
	 * go to the end of the task comm
	 */
	start=end;

	/*
	 * now pick up the pid
	 */
	pid = strtol(start, &end, 10);

	/*
	 * if this pid isn't runnable then
	 * skip all the rest, move to the 
	 * end of the line and return
	 */
	if (!is_runnable(pid)) {
		*t = NULL;
		return nextline(start);
	}

	/*
	 * go to the end of the pid
	 */
	start=end;
	/*
	 * skip the tree-key
	 */
	start = skipspaces(start);
	start = skipchars(start);

	/*
	 * pick up the context switch count
	 */
	ctxsw = strtol(start, &end, 10);
	start = end;

	/*
	 * get the priority
	 */
	prio = strtol(start, &end, 10);

	/*
	 * malloc a task_info structure and fill it in
	 */
	task = alloc_task();
	if (task == NULL) {
		warn("failed to allocate memory for task structure");
		*t = NULL;
		return nextline(start);
	}
	strncpy(task->comm, comm, comm_size);
	task->comm[comm_size] = 0;
	task->pid = pid;
	task->ctxsw = ctxsw;
	task->prio = prio;
	task->since = time(NULL);
	*t = task;
	return start;
}

/*
 * loop through task block in debug info
 * looking for runnable-but-not-running tasks
 * At this point buffer points to a null-terminated
 * string that represents the tasks on a particular cpu
 */
static int parse_tasks(int cpu, char *buffer)
{
	struct task_info *task;
	char *start = buffer;
	int len = strlen(buffer);
	char *end = start+len;
	int waiting_tasks = 0;
	struct task_list *update = &updating[cpu];

	assert(list_has_tasks(update) == false);

	while(running && start && start < end) {
		task = NULL;
		start = parse_taskline(start, &task);
		if (task) {
			add_task_to_list(update, task);
			check_list(update);
			waiting_tasks++;
			info(3, "task added update[%d]: %s (%d) (ctxsw: %d)\n",
			     cpu, task->comm, task->pid, task->ctxsw);
		}
	}
	return running ? waiting_tasks : 0;
}

/*
 * read task state and parse the result
 * This function updates the 'updating' global variable
 * with tasks that are in a runnable state but currently not
 * on a cpu. The 'updating' variable is an array of struct
 * task_list structures, one for each configured cpu. 
 */
int get_update(void)
{
	int retval;
	int waiting_threads = 0;
	int cpu;
	char *start, *end;
	char *next_cpu_block;
	boolean more_cpus = true;

	/*
	 * read the current state of threads in the system
	 */

	retval = read_sched_debug();
	if (retval < 0)
		return 0;
		
	/*
	 * now parse the current state
	 */
	start = sched_debug_buffer;
	
	/*
	 * find the first cpu block
	 */
	next_cpu_block = strstr(start, CPU_MARKER);
	if (start == NULL) {
		warn("invalid buffer (partial read from /proc/sched_debug?)\n");
		return 0;
	}

	/* loop through the buffer, processing each cpu block listed */
	while (more_cpus && running) {
	
		start = next_cpu_block + strlen(CPU_MARKER);
		
		/* 
		 * save the cpu number
		 */
		cpu = strtol(start, &end, 10);
		if (cpu == LONG_MIN || cpu == LONG_MAX) {
			warn("invalid input format for cpu block!");
			break;
		}
		
		/*
		 * find the next cpu block so we can null terminate
		 * what we're about to parse
		 */
		next_cpu_block = strstr(end, CPU_MARKER);
		if (next_cpu_block == NULL)
			more_cpus = false;
		else
			next_cpu_block[-1] = '\0';
		
		/*
		 * if we aren't monitoring this cpu, skip parsing it
		 */
		if (should_monitor(cpu) == false)
			continue;

		/*
		 * find the start of the waiting tasks block
		 */
		start = strstr(end, TASK_MARKER);

		/* 
		 * move past the task header lines
		 */
		start = strstr(start, HDREND_MARKER);
		if (start == NULL) {
			warn("incomplete read of /proc/sched_debuginfo");
			return 0;
		}
		start += strlen(HDREND_MARKER);

		/*
		 * now parse the tasks
		 */
		waiting_threads += parse_tasks(cpu, start);
	}
	return waiting_threads;
}

