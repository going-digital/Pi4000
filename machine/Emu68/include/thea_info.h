/* SPDX-License-Identifier: MPL-2.0
 * Pi4000 virtual machine only. Read-only aligned longs, high byte first.
 * Read the signature first, then the remaining words in order. */
#ifndef THEA_INFO_H
#define THEA_INFO_H
#include <stdint.h>
#define THEA_BASE 0xde7f00u
#define THEA_MAGIC 0x41313201u /* A12, protocol 1 */
enum { INFO_MAGIC, INFO_CPU, INFO_FPU, INFO_JIT, INFO_HOST, INFO_BOARD,
       INFO_MHZ, INFO_TEMP, INFO_EXTENSIONS, INFO_VERSION, INFO_WORDS=16 };
struct thea_info { uint32_t words[INFO_WORDS]; };

static inline void thea_init(struct thea_info *s, unsigned model, unsigned fpu,
                             uint32_t jit, unsigned host, const char *version)
{
    *s=(struct thea_info){{THEA_MAGIC, model, fpu, jit, host, 0, 0, UINT32_MAX}};
    for(unsigned i=0; i<27 && version[i]; ++i)
        s->words[INFO_VERSION+i/4] |= (uint32_t)(uint8_t)version[i] << (24-8*(i%4));
}

#ifdef FRF_VIRTUAL_AGA
/* Use the same shared mailbox as the OSD. Never wait for a busy owner. */
static inline void thea_pi_status(struct thea_info *s)
{
    extern int frf_mbox_property(uint32_t *, uint32_t, int, uint32_t);
    uint32_t msg[]={17*4,0, 0x10002,4,0,0, 0x30047,8,0,3,0, 0x30006,8,0,0,0, 0};
    for(unsigned i=0;i<17;i++) msg[i]=__builtin_bswap32(msg[i]);
    if(frf_mbox_property(msg,sizeof msg,0,50)) return;
    for(unsigned i=0;i<17;i++) msg[i]=__builtin_bswap32(msg[i]);
    if(msg[4]==0x80000004) s->words[INFO_BOARD]=msg[5];
    if(msg[8]==0x80000008 && msg[9]==3) s->words[INFO_MHZ]=msg[10]/1000000;
    if(msg[13]==0x80000008 && !msg[14] && msg[15]<150000)
        s->words[INFO_TEMP]=msg[15]/1000;
}
#endif
#endif
