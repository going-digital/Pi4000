// SPDX-License-Identifier: MIT
// Apple silicon cost probe for the Hybrid exact-add path. Representative
// instruction sequences, not guest timings. Build with clang -O2.
#include <stdint.h>
#include <stdio.h>
#include <time.h>
static uint64_t now(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
#define ADD "fadd d0,d0,d1\n"
#define GUARDS "ldp w8,w9,[%1]\ncbz w8,2f\ntst w9,#3\nb.ne 2f\n"
#define CLEAR "msr fpsr,xzr\n"
#define FLAGS "mrs x8,fpsr\ncbnz w8,2f\n"
#define CHECK "fmov x9,d0\nubfx x10,x9,#52,#11\ncbz x10,2f\nsub x10,x10,#2047\ncbz x10,2f\n"
#define STATUS "bic w11,w11,#0xff00\nbic w11,w11,#0xf000000\nlsr x9,x9,#63\nbfi w11,w9,#27,#1\nfmov d2,x12\n"
#define RUN(label,code) do { \
    unsigned count=1000000; uint64_t start=now(); \
    __asm__ volatile("fmov d0,#1.0\nfmov d1,#1.0\nmov w11,wzr\nmov x12,xzr\n.p2align 5\n1:\n" code \
        "subs %w0,%w0,#1\nb.ne 1b\n2:\n" : "+&r"(count) : "r"(state) : \
        "x8","x9","x10","x11","x12","d0","d1","d2","cc","memory"); \
    uint64_t elapsed=now()-start; if(count) return 1; \
    printf("%s,%.4f\n",label,elapsed/1000000.0); \
} while (0)
int main(void) {
    unsigned state[]={1,128};
    puts("path,ns_per_iteration");
    for(int i=0;i<11;i++) {
        RUN("add", ADD);
        RUN("guards", GUARDS ADD);
        RUN("clear", GUARDS CLEAR ADD);
        __asm__ volatile(CLEAR);
        RUN("read", GUARDS ADD FLAGS);
        RUN("flags", GUARDS CLEAR ADD FLAGS);
        RUN("range", GUARDS CLEAR ADD FLAGS CHECK);
        RUN("status", GUARDS CLEAR ADD FLAGS CHECK STATUS);
    }
    return 0;
}
