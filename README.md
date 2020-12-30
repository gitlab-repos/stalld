# stalld

This is the README.md for version 2 of stalld, which has been
rewritten to be singly threaded and to run as a SCHED_DEADLINE
program. 

The **stalld** program (which stands for 'stall daemon') is a
mechanism to prevent the *starvation* or *stall* of tasks in a Linux
system.

The premise is to start stalld on a *housekeeping* cpu (one that is
not used for application purposes) and to periodically monitor the
state of each thread in the system, looking for a thread that has been
on a run queue (i.e. ready to run) for a specifed length of time
without being run. This condition is usually hit when the thread is on
the same cpu as a high-priority cpu-intensive task and therefore is
being given no opportunity to run.

When a thread is judged to be starving, stalld changes that thread to
use the SCHED_DEADLINE policy and allows the thread to run for some
*periods*, giving the thread a small slice of the cputime for each
period. When the thread has completed running for it's allowed period
its original policy is restored. The stalld daemon will only boost
one thread per cpu, so if multiple threads are starved on a cpu they
will be boosted serially. 

## Command Line Options

`Usage: stalld [-l] [-v] [-k] [-s] [-f] [-h] [-R]
          [-c cpu-list]
          [-p time in ns] [-r time in ns]
          [-d time in seconds] [-t time in seconds]`

### Logging options
- -l/--log_only: only log information (do not boost) [false]
- -v/--verbose: print info to the std output [false]
- -k/--log_kmsg: print log to the kernel buffer [false]
- -s/--log_syslog: print log to syslog [true]
- -R/--running_stats: periodically write status to shared memory [false]

### Startup options
- -c/--cpu: list of cpus to monitor for stalled threads [all cpus]
- -f/--foreground: run in foreground [false but true when -v]
- -P/--pidfile: write daemon pid to specified file [no pidfile]

### Boosting options
- -p/--boost_period: SCHED_DEADLINE period [ns] that the starving task will receive [1000000000]
- -r/--boost_runtime: SCHED_DEADLINE runtime [ns] that the starving task will receive [20000]
- -d/--boost_duration: how long [s] the starving task will run with SCHED_DEADLINE [3]

### Monitoring options
- -t/--starving_threshold: how long [s] the starving task will wait before being boosted [60]

### Miscellaneous
- -h/--help: print this menu

## Repositories
The repository at https://gitlab.com/rt-linux-tools/stalld is the main
repository, where the development takes place.

The repository at https://git.kernel.org/pub/scm/utils/stalld/stalld.git is the
distribution repository, where distros can pick the latest released version.
