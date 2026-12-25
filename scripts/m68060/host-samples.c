/* SPDX-License-Identifier: MPL-2.0 */
#include "host-samples.h"
#include <sys/time.h>
#include <inttypes.h>
#include <limits.h>
#include <time.h>
static uint64_t process_start,thread_start;
static uint64_t cpu_ns(clockid_t clock)
{
    struct timespec t;
    if(clock_gettime(clock,&t)) return 0;
    return (uint64_t)t.tv_sec*1000000000+t.tv_nsec;
}

volatile sig_atomic_t sample_area, no_thread_samples;
uint64_t display_ns, pacing_ns;
static volatile sig_atomic_t count[SAMPLE_COUNT];
static int active;

/* Single-threaded guest. A sampling tick never dereferences the JIT or
 * guest memory. CPU time excludes the frontend's intentional sleeps. */
static void sample(int signal_number)
{
    (void)signal_number;
    sig_atomic_t i=sample_area;
    if(count[i]<INT_MAX) count[i]++;
}

void sample_start(void)
{
    process_start=cpu_ns(CLOCK_PROCESS_CPUTIME_ID);
    thread_start=cpu_ns(CLOCK_THREAD_CPUTIME_ID);
    if(no_thread_samples) return;
    struct sigaction action={.sa_handler=sample,.sa_flags=SA_RESTART};
    struct itimerval timer={{0,1009},{0,1009}};
    sigemptyset(&action.sa_mask);
    if(sigaction(SIGPROF,&action,NULL) || setitimer(ITIMER_PROF,&timer,NULL))
        perror("CPU sampling unavailable");
    else active=1;
}

void sample_end(FILE *out)
{
    uint64_t process=cpu_ns(CLOCK_PROCESS_CPUTIME_ID),thread=cpu_ns(CLOCK_THREAD_CPUTIME_ID);
    if(process_start && process>=process_start && thread_start && thread>=thread_start)
        fprintf(out,",\"process_cpu_ns\":%" PRIu64 ",\"main_cpu_ns\":%" PRIu64,
                process-process_start,thread-thread_start);
    if(active) {
        struct itimerval off={0};
        setitimer(ITIMER_PROF,&off,NULL);
    }
    fprintf(out,",\"samples\":{\"cpu\":%d,\"chipset\":%d,\"render\":%d,"
            "\"display\":%d,\"frontend\":%d},\"display_ns\":%" PRIu64
            ",\"pacing_ns\":%" PRIu64,count[CPU_LOOP],count[CHIPSET],count[RENDER],
            count[DISPLAY],count[FRONTEND],display_ns,pacing_ns);
}
