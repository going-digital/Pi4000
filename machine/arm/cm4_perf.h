#pragma once
#include <stdint.h>

#ifdef CM4_PERF
/* One writer per group. The service core samples without stopping either producer. */
struct cm4_stats {
    uint64_t ins, epochs, last, lru, hash, rom, verify, rejected, verify_ticks, translate, translate_ticks;
    uint64_t frames __attribute__((aligned(128)));
    uint64_t display_ticks;
};
extern struct cm4_stats cm4_stats;
extern uint32_t cm4_mips;
#define PERF_READ(f) __atomic_load_n(&cm4_stats.f, __ATOMIC_RELAXED)
#define PERF_SET(f,v) __atomic_store_n(&cm4_stats.f, (v), __ATOMIC_RELAXED)
#define PERF_ADD(f,v) PERF_SET(f, PERF_READ(f)+(v))
static inline uint64_t perf_ticks(void)
{
    uint64_t t;
    __asm__ volatile("mrs %0, cntvct_el0" : "=r"(t) :: "memory");
    return t;
}
#define PERF_START(t) uint64_t t = perf_ticks()
#else
#define PERF_ADD(f,v) ((void)0)
#define PERF_START(t) ((void)0)
#endif
