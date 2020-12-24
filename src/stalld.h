/*
 * Data structures, constants and function prototypes
 * used by stalld
 * SPDX-License-Identifier: GPL-2.0
 *
 * Copyright (C) 2020 Red Hat Inc, Daniel Bristot de Oliveira <bristot@redhat.com>
 *
 */
#ifndef __STALLD_H__
#define __STALLD_H__

#include <assert.h>

typedef enum {
	false = 0,
	true,
} boolean;

typedef enum {
	UNKNOWN_TASK_FORMAT = 0,
	OLD_TASK_FORMAT, 
	NEW_TASK_FORMAT,
} task_format_t;


#define BUFFER_SIZE		(400*1024)
#define MAX_WAITING_PIDS	30
#define NSEC_PER_SEC 		1000000000
#define MSEC_PER_SEC		1000000

#ifdef __x86_64__
# define __NR_sched_setattr 314
# define __NR_sched_getattr 315
#elif __i386__
# define __NR_sched_setattr 351
# define __NR_sched_getattr 352
#elif __arm__
# define __NR_sched_setattr 380
# define __NR_sched_getattr 381
#elif __aarch64__
# define __NR_sched_setattr 274
# define __NR_sched_getattr 275
#elif __powerpc__
# define __NR_sched_setattr 355
# define __NR_sched_getattr 356
#elif __s390x__
# define __NR_sched_setattr 345
# define __NR_sched_getattr 346
#endif

struct sched_attr {
       uint32_t size;
       uint32_t sched_policy;
       uint64_t sched_flags;
       int32_t sched_nice;
       uint32_t sched_priority;
       uint64_t sched_runtime;
       uint64_t sched_deadline;
       uint64_t sched_period;
};

static inline int sched_setattr(pid_t pid, const struct sched_attr *attr,
                 unsigned int flags) {
       return syscall(__NR_sched_setattr, pid, attr, flags);
}

static inline int sched_getattr(pid_t pid, struct sched_attr *attr,
                 unsigned int size, unsigned int flags)
{
       return syscall (__NR_sched_getattr, pid , attr, size, flags);
}

#define COMM_SIZE		15

/* 
 * information about running tasks on a cpu 
 */
struct task_info {
	struct task_info *next;
	struct task_info *prev;
	int pid;
	int prio;
	int ctxsw;
	time_t since;
	struct sched_attr attr;
	boolean boosting;
	char comm[COMM_SIZE+1];
};

/*
 * a list of tasks for a particular cpu
 * allocated as part of an array, indexed by cpuid
 */
struct task_list {
	struct task_info *head;
	int num_tasks;
	int cpu;
	boolean monitoring;
	const char *name;
};

/*
 * statistics about the current state of a run
 */
struct statistics {
	time_t start;		// run start time
	ulong watching;		// # currently watching tasks
	ulong tot_watching;	// total number of watched tasks
	ulong boosting;		// # currently boosting tasks
	ulong total_boosts;	// total number of boosts
	ulong max_parse_time;	// max time to parse sched_debug
	ulong cur_parse_time;	// latest time to parse sched_debug
	ulong max_apply_time;	// max time to apply updates
	ulong cur_apply_time;	// current time to apply updates
	ulong max_stall_check;	// max time to check for stalls
	ulong cur_stall_check;	// current time to check for stalls
	ulong max_boost_check;	// max time to check boosting complete
	ulong cur_boost_check;	// current time to check boosting complete
	ulong max_loop_time;	// max time to complete one processing loop
	ulong cur_loop_time;	// current time to complete one processing loop
};

/*
 * shared variables 
 */
extern boolean running;

extern int config_verbose;
extern int config_write_kmesg;
extern int config_log_syslog;
extern int config_log_only;
extern int config_foreground;
extern int config_nr_cpus;
extern task_format_t config_task_format;
extern unsigned long config_dl_period;
extern unsigned long config_dl_runtime;
extern unsigned long config_fifo_priority;
extern unsigned long config_force_fifo;
extern long config_starving_threshold;
extern long config_boost_duration;
extern long config_aggressive;
extern int config_monitor_all_cpus;
extern char *config_monitored_cpus;
extern boolean config_running_stats;
extern char pidfile[];
extern struct task_list *boosting;
extern struct task_list *watching;
extern struct task_list *updating;
extern struct statistics stats;
extern const char version[];
extern struct timespec start_time;
extern struct timespec parsing_time;
extern struct timespec apply_time;
extern struct timespec check_time;
extern struct timespec boost_time;

/*
 * inline functions
 */

#define NS_PER_SEC 1000000000
#define US_PER_SEC 1000000
#define MS_PER_SEC 1000

static inline void normalize_timespec(struct timespec *ts)
{
        while (ts->tv_nsec >= NS_PER_SEC) {
                ts->tv_nsec -= NS_PER_SEC;
                ts->tv_sec++;
        }
}

/* task list helpers */
static inline int get_list_count(struct task_list *l)
{
	if (l)
		return l->num_tasks;
	return 0;
}

static inline void set_list_count(struct task_list *l, int count)
{
	if (l)
		l->num_tasks = count;
}

static inline struct task_info *get_list_head(struct task_list *l)
{
	if (l)
		return l->head;
	return NULL;
}

static inline void set_list_head(struct task_list *l, struct task_info *t)
{
	if (l)
		l->head = t;
	if (t)
		assert(t->next && t->prev);
}

static inline struct task_info *get_list_tail(struct task_list *l)
{
	if (l && l->head)
		return l->head->prev;
	return NULL;
}

static inline void init_list_head(struct task_list *l)
{
	if (l) {
		l->head = NULL;
		l->num_tasks = 0;
	}
}

static inline void dec_list_count(struct task_list *l)
{
	if (l && l->num_tasks) {
		l->num_tasks--;
		if (l->num_tasks == 0)
			l->head = NULL;
	}
}

static inline void inc_list_count(struct task_list *l)
{
	if (l)
		l->num_tasks++;
}

static inline boolean list_has_tasks(struct task_list *l)
{
	if (l)
		return l->num_tasks != 0;
	return false;
}

static inline boolean list_is_empty(struct task_list *l)
{
	return (list_has_tasks(l) == false);
}


static inline time_t get_task_wait(struct task_info *task, time_t now)
{
	return (now - task->since);
}


/*
 * forward function definitions
 */

void die(const char *fmt, ...);
void warn(const char *fmt, ...);
void info(int level, const char *fmt, ...);
void log_msg(const char *fmt, ...);
void timestamp(struct timespec *t);


long get_long_from_str(char *start);
int turn_off_rt_throttling(void);
int setup_signal_handling(void);
void deamonize(void);
int setup_hr_tick(void);
boolean should_monitor(int cpu);
void usage(const char *fmt, ...);
void write_pidfile(void);
int parse_args(int argc, char **argv);
void init_parser_buffers(void);
task_format_t detect_task_format(void);
int get_update(void);

// tasks.c
struct task_info *alloc_task(void);
void free_task(struct task_info *t);
struct task_list *alloc_task_list_array(int n);
void add_task_to_list(struct task_list *list, struct task_info *task);
struct task_info *remove_pid_from_list(struct task_list *list, int pid);
struct task_info *remove_task_from_list(struct task_list *list, struct task_info *task);
struct task_info *remove_head_from_list(struct task_list *list);
struct task_info *find_pid(struct task_list *list, int pid);
void move_task_to_list(struct task_list *src, struct task_list *dst, struct task_info *task);
int boost_task(struct task_list *list);
void deboost_task(struct task_list *list);
boolean task_is_stalled(struct task_info *task);
boolean task_finished_boosting(struct task_info *task);
void free_task_list(struct task_list *list);
void check_list(struct task_list *list);
void check_task(struct task_info *task);
ulong num_tasks_in_lists(struct task_list *list);
boolean task_exists(struct task_info *task);
struct task_info *find_soonest_boost(void);

// stats.c
void rstat_setup(void);
void update_times(struct timespec *start, struct timespec *parse,
		  struct timespec *apply, struct timespec *check,
		  struct timespec *boost);
void process_stats(void);
#endif /* __STALLD_H__ */
