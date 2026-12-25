/* SPDX-License-Identifier: MPL-2.0 */
#include <pthread.h>
#include <sched.h>

/* One outstanding frame. Busy stays set until the last framebuffer
 * write, so the producer never overwrites pixels under the consumer. */
static pthread_t thread;
static pthread_mutex_t lock=PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t changed=PTHREAD_COND_INITIALIZER;
static int busy,quit,threaded,scalar;
static unsigned presented;
static uint64_t submit_ns;
static uint32_t pixels[AGA_OUT_W*AGA_OUT_H];

static void *display_loop(void *unused)
{
    (void)unused;
    cpu_set_t allowed;
    int core=-1;
    if(!sched_getaffinity(0,sizeof allowed,&allowed) && CPU_COUNT(&allowed)>1) {
        for(int i=CPU_SETSIZE-1;i>=0;i--) if(CPU_ISSET(i,&allowed)) {
            CPU_ZERO(&allowed);
            CPU_SET(i,&allowed);
            if(!sched_setaffinity(0,sizeof allowed,&allowed)) core=i;
            break;
        }
    }
    fprintf(stderr,"Presentation worker core=%d (-1 automatic)\n",core);
    pthread_mutex_lock(&lock);
    for(;;) {
        while(!busy && !quit) pthread_cond_wait(&changed,&lock);
        if(!busy) break;
        pthread_mutex_unlock(&lock);
        uint64_t start=monotonic_ns();
        draw(screen,pixels,capture,1);
        display_ns+=monotonic_ns()-start;
        presented++;
        pthread_mutex_lock(&lock);
        busy=0;
        pthread_cond_signal(&changed);
    }
    pthread_mutex_unlock(&lock);
    return NULL;
}

static void display_start(void)
{
    const char *mode=getenv("M68060_DISPLAY");
    if(!mode) mode="neon";
    if(!strcmp(mode,"off")) {
        if(!unpaced || capture) exit(2);
        return;
    }
    if(!strcmp(mode,"pixel")) view.mode=PIXEL;
    else if(!strcmp(mode,"scalar")) scalar=1;
    else if(!strcmp(mode,"worker")) {
        if(screen.base && !pthread_create(&thread,NULL,display_loop,NULL)) {
            threaded=1;
            /* ITIMER_PROF includes other threads in the main thread's
             * sample buckets. Report elapsed times only in this mode. */
            no_thread_samples=1;
        } else fprintf(stderr,"No display worker, using synchronous NEON\n");
    } else if(strcmp(mode,"neon")) exit(2);
    fprintf(stderr,"Display %s %ux%u pitch=%u bpp=%u red=%u blue=%u\n",
            mode,screen.w,screen.h,screen.pitch,screen.bpp,screen.red,screen.blue);
}

static void submit(const uint32_t *src)
{
    uint64_t start=monotonic_ns();
    if(threaded) {
        pthread_mutex_lock(&lock);
        while(busy) pthread_cond_wait(&changed,&lock);
        memcpy(pixels,src,sizeof pixels);
        busy=1;
        pthread_cond_signal(&changed);
        pthread_mutex_unlock(&lock);
        submit_ns+=monotonic_ns()-start;
    } else {
        draw(screen,src,capture,!scalar);
        display_ns+=monotonic_ns()-start;
        presented++;
    }
}

void linux_finish(void)
{
    if(!threaded) return;
    pthread_mutex_lock(&lock);
    quit=1;
    pthread_cond_signal(&changed);
    pthread_mutex_unlock(&lock);
    pthread_join(thread,NULL);
    threaded=0;
    fprintf(stderr,"Presented=%u submit_ns=%" PRIu64 " display_ns=%" PRIu64 "\n",
            presented,submit_ns,display_ns);
}
