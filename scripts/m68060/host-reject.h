/* SPDX-License-Identifier: MPL-2.0 */
/* Sample one hot rejected prefix per 256 attempts. Bound storage and
 * never read an extension through MMIO or across the mapped page. */
struct reject_site { uint32_t pc,words,count; unsigned kind; };
enum { REJECT_SLOTS=8192 };
static struct reject_site rejects[REJECT_SLOTS];
static unsigned reject_serial;
static void reject_sample(unsigned pc,const uint8_t *code,unsigned kind)
{
    if(!profile_path || (++reject_serial&255) || (pc&4095)>4092) return;
    uint32_t words=((unsigned)code[0]<<24)|(code[1]<<16)|(code[2]<<8)|code[3];
    unsigned i=((pc ^ words ^ (kind*7919u))*2654435761u)>>19;
    for(unsigned k=0;k<8;k++) {
        struct reject_site *s=&rejects[(i+k)&(REJECT_SLOTS-1)];
        if(!s->count || (s->pc==pc && s->words==words && s->kind==kind)) {
            s->pc=pc; s->words=words; s->kind=kind; s->count++;
            return;
        }
    }
    profile.reject_dropped++;
}
