/* SPDX-License-Identifier: MPL-2.0
 * Sample every 256th occurrence independently for each operation and
 * execution path. Counts include rare operations even with one sample. */
struct fp_cost { uint64_t count,ns,samples; };
static struct fp_cost fp_costs[2][384];
static int fp_checked_only;
static unsigned fp_bucket(unsigned op,unsigned ext)
{
    if((op&0xff80)==0xf280) return 256+(op&127);
    if((op&0xffc0)!=0xf200) return 384;
    if(ext&0x8000) return 240+(ext>>12);
    if((ext&0xe000)==0x6000) return 232+((ext>>10)&7);
    return ext&127;
}
static uint64_t fp_clock(unsigned path,unsigned index)
{
    if(!profile_path || index>=384 || (fp_costs[path][index].count&255)) return 0;
    return host_nanoseconds();
}
static void fp_charge(unsigned path,unsigned index,uint64_t start)
{
    if(!profile_path || index>=384) return;
    struct fp_cost *c=&fp_costs[path][index];
    c->count++;
    if(start) {
        c->ns+=host_nanoseconds()-start;
        c->samples++;
    }
}
static void fp_report(FILE *out)
{
#ifdef HOST_FAST_FPU
    fputs(",\"fpu\":\"Fast FP64 FTZ\"",out);
#endif
    fputs(",\"fp_costs\":{",out);
    int comma=0;
    for(int p=0;p<2;p++) for(unsigned i=0;i<384;i++) {
        struct fp_cost *c=&fp_costs[p][i];
        if(!c->count) continue;
        fprintf(out,"%s\"%s-%s%02x\":{\"count\":%" PRIu64 ",\"samples\":%" PRIu64
                ",\"sample_ns\":%" PRIu64 "}",comma?",":"",p?"resident":"checked",
                i>=256?"fb":"op",i&255,c->count,c->samples,c->ns);
        comma=1;
    }
    fputc('}',out);
}
