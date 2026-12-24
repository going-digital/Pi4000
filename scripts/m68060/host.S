// SPDX-License-Identifier: MPL-2.0
#ifndef __APPLE__
#define _host_execute host_execute
#define _host_exception host_exception
#endif
.text
.globl _host_execute
_host_execute:
    stp x19,x20,[sp,#-192]!
    stp x21,x22,[sp,#16]
    stp x23,x24,[sp,#32]
    stp x25,x26,[sp,#48]
    stp x27,x28,[sp,#64]
    stp x29,x30,[sp,#80]
    stp d8,d9,[sp,#96]
    stp d10,d11,[sp,#112]
    stp d12,d13,[sp,#128]
    stp d14,d15,[sp,#144]
    mrs x3,fpcr
    mrs x4,fpsr
    stp x3,x4,[sp,#160]
    str x2,[sp,#176]
    movi v20.16b,#0
    mov v20.d[1],x0
    ldp w19,w20,[x2]
    ldp w21,w22,[x2,#8]
    ldp w23,w24,[x2,#16]
    ldp w25,w26,[x2,#24]
    ldp w13,w14,[x2,#32]
    ldp w15,w16,[x2,#40]
    ldp w17,w27,[x2,#48]
    ldp w28,w29,[x2,#56]
    ldr w12,[x2,#64]
    ldr q19,[x2,#80]
    ldr q21,[x2,#96]
    ldp d8,d9,[x2,#112]
    ldp d10,d11,[x2,#128]
    ldp d12,d13,[x2,#144]
    ldp d14,d15,[x2,#160]
    blr x1
    ldr x2,[sp,#176]
    stp w19,w20,[x2]
    stp w21,w22,[x2,#8]
    stp w23,w24,[x2,#16]
    stp w25,w26,[x2,#24]
    stp w13,w14,[x2,#32]
    stp w15,w16,[x2,#40]
    stp w17,w27,[x2,#48]
    stp w28,w29,[x2,#56]
    str w12,[x2,#64]
    str q19,[x2,#80]
    str q21,[x2,#96]
    stp d8,d9,[x2,#112]
    stp d10,d11,[x2,#128]
    stp d12,d13,[x2,#144]
    stp d14,d15,[x2,#160]
    ldp x3,x4,[sp,#160]
    msr fpcr,x3
    msr fpsr,x4
    ldp d8,d9,[sp,#96]
    ldp d10,d11,[sp,#112]
    ldp d12,d13,[sp,#128]
    ldp d14,d15,[sp,#144]
    ldp x21,x22,[sp,#16]
    ldp x23,x24,[sp,#32]
    ldp x25,x26,[sp,#48]
    ldp x27,x28,[sp,#64]
    ldp x29,x30,[sp,#80]
    ldp x19,x20,[sp],#192
    ret
.globl _host_exception
_host_exception:
#ifdef __APPLE__
    adrp x2,_host_fault@PAGE
    add x2,x2,_host_fault@PAGEOFF
#else
    adrp x2,host_fault
    add x2,x2,:lo12:host_fault
#endif
    str w1,[x2]
    ldr w1,[sp]
    str w1,[x2,#4]
    ldr w1,[sp,#8]
    str w1,[x2,#8]
    ret
