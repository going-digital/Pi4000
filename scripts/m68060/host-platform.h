/* SPDX-License-Identifier: MPL-2.0 */
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#ifdef __APPLE__
#include <pthread.h>
#include <libkern/OSCacheControl.h>
static uint64_t host_nanoseconds(void)
{
    return clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
}
static void *host_allocate(size_t size)
{
    return mmap(NULL,size,PROT_READ|PROT_WRITE|PROT_EXEC,MAP_ANON|MAP_PRIVATE|MAP_JIT,-1,0);
}
static void host_writable(uint32_t *dest,size_t size)
{
    pthread_jit_write_protect_np(0);
}
static void host_executable(uint32_t *dest,size_t size,unsigned words,unsigned adapter)
{
    pthread_jit_write_protect_np(1);
    sys_icache_invalidate(dest,words*4);
    if(adapter) sys_icache_invalidate(dest+adapter-1,4);
}
#elif defined(__linux__) && defined(__aarch64__)
#include <sys/auxv.h>
static size_t page_size;
static uint64_t host_nanoseconds(void)
{
    struct timespec ts;
    if(clock_gettime(CLOCK_MONOTONIC,&ts)) { perror("clock_gettime"); exit(2); }
    return (uint64_t)ts.tv_sec*1000000000+ts.tv_nsec;
}
static void *host_allocate(size_t size)
{
    unsigned long page=getauxval(AT_PAGESZ);
    if(!page) { fputs("Invalid page size\n",stderr); exit(2); }
    page_size=(size_t)page;
    return mmap(NULL,size,PROT_NONE,MAP_ANONYMOUS|MAP_PRIVATE,-1,0);
}
/* Publication is single-threaded. A page may contain multiple fragments,
 * including the chain adapter outside the main emitted instruction range. */
static void host_protect(void *dest,size_t size,int mode)
{
    size_t offset=(uintptr_t)dest%page_size;
    if(mprotect((char *)dest-offset,size+offset,mode)) {
        perror("JIT mprotect");
        exit(2);
    }
}
static void host_writable(uint32_t *dest,size_t size)
{
    host_protect(dest,size,PROT_READ|PROT_WRITE);
}
static void host_executable(uint32_t *dest,size_t size,unsigned words,unsigned adapter)
{
    __builtin___clear_cache((char *)dest,(char *)(dest+words));
    if(adapter) __builtin___clear_cache((char *)(dest+adapter-1),(char *)(dest+adapter));
    host_protect(dest,size,PROT_READ|PROT_EXEC);
}
#else
#error Unsupported hosted JIT target
#endif
