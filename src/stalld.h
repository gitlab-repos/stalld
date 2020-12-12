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

/* information about running tasks on a cpu */
struct task_info {
	struct task_info *next;
	int pid;
	int prio;
	int ctxsw;
	time_t since;
	struct sched_attr attr;
	char comm[COMM_SIZE+1];
};

#define NS_PER_SEC 1000000000
static inline void normalize_timespec(struct timespec *ts)
{
        while (ts->tv_nsec >= NS_PER_SEC) {
                ts->tv_nsec -= NS_PER_SEC;
                ts->tv_sec++;
        }
}

/*
 * forward function definitions
 */

void die(const char *fmt, ...);
void warn(const char *fmt, ...);
void info(const char *fmt, ...);
void log_msg(const char *fmt, ...);
void timestamp(struct timespec *t);


long get_long_from_str(char *start);
void show_timing(struct timespec *start, struct timespec *parse,
		 struct timespec *check, struct timespec *boost);
int turn_off_rt_throttling(void);
int setup_signal_handling(void);
void deamonize(void);
int setup_hr_tick(void);
int should_monitor(int cpu);
void usage(const char *fmt, ...);
void write_pidfile(void);
int parse_args(int argc, char **argv);
void init_parser_buffers(void);
task_format_t detect_task_format(void);
int get_update(void);

// tasks.c
struct task_info *alloc_task(void);
void free_task(struct task_info *t);
void free_task_list(struct task_info *t);
int boost_task(struct task_info *task);
void add_to_task_list(struct task_info **list, int cpu, struct task_info *task);
void restore_policy(struct task_info *task);
struct task_info *find_task(struct task_info *task, struct task_info *list);
void append_task_to_list(struct task_info *task, struct task_info *list);
struct task_info *find_task(struct task_info *task, struct task_info *list);
void append_task_to_list(struct task_info *task, struct task_info *list);

/*
 * shared variables 
 */
extern int running;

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
extern char pidfile[];
extern struct task_info **boosting;
extern struct task_info **watching;
extern struct task_info **updating;

#endif /* __STALLD_H__ */
