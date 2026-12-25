/* SPDX-License-Identifier: MPL-2.0 */
struct cadence {
    uint64_t ns,probe,front;
    uint32_t frame,skipped,repeat,lines,level,pc,ops,checked;
};
static struct cadence *events;
static unsigned recorded,capacity;
static unsigned char thumbs[160][72][200][3];
static unsigned shots;
static FILE *trace_out;
static void (*original_frame)(void *);
static void flush_trace(void)
{
    if(!trace_out) return;
    fputs("frame,ns,probe_ns,frontend_ns,skipped_total,repeat,lines,audio_total,pc,ops_total,checked_total\n",trace_out);
    for(unsigned i=0;i<recorded;i++){
        struct cadence *v=events+i;
        fprintf(trace_out,"%u,%llu,%llu,%llu,%u,%u,%u,%u,%08x,%u,%u\n",v->frame,
            (unsigned long long)v->ns,(unsigned long long)v->probe,(unsigned long long)v->front,
            v->skipped,v->repeat,v->lines,v->level,v->pc,v->ops,v->checked);
    }
    if(ferror(trace_out) || fclose(trace_out)) perror("frame trace");
    trace_out=NULL;
    if(shots && getenv("M68060_CONTACT")) {
        FILE *f=fopen(getenv("M68060_CONTACT"),"wbx");
        if(!f) { perror("contact"); return; }
        fprintf(f,"P6\n800 %u\n255\n",((shots+3)/4)*72);
        for(unsigned i=0;i<shots;i+=4)
            for(unsigned y=0;y<72;y++) for(unsigned j=0;j<4;j++)
                fwrite(thumbs[i+j][y],1,600,f);
        fclose(f);
    }
}
static void record_frame(void *u)
{
    static uint32_t prev[AGA_OUT_W*AGA_OUT_H];
    if(recorded>=capacity) { if(original_frame) original_frame(u); return; }
    struct cadence *v=events+recorded;
    uint64_t begin=host_nanoseconds();
    v->ns=begin;
    v->frame=aga_frame_count(aga);
    v->skipped=aga_frames_skipped(aga);
    v->lines=aga_last_frame_display_lines(aga);
    v->pc=cpu.PC;
    v->ops=profile.resident_ops+profile.checked;
    v->checked=profile.checked;
    uint32_t on[4],words[4],nz[4];
    aga_audio_stats(aga,on,words,nz);
    v->level=nz[0]+nz[1]+nz[2]+nz[3];
    const uint32_t *fb=aga_framebuffer(aga);
    v->repeat=recorded && !__builtin_memcmp(fb,prev,sizeof prev);
    if(!v->repeat) __builtin_memcpy(prev,fb,sizeof prev);
    recorded++;
    if(recorded%250==0) {
        if(shots<160 && getenv("M68060_CONTACT")) {
            for(unsigned y=0;y<72;y++) for(unsigned x=0;x<200;x++){
                unsigned color=fb[(y*AGA_OUT_H/72)*AGA_OUT_W+x*AGA_OUT_W/200];
                for(unsigned c=0;c<3;c++) thumbs[shots][y][x][c]=color>>(16-8*c);
            }
            shots++;
        }
        fprintf(stderr,"cadence frame=%u pc=%08x lines=%u skipped=%u energy=%u checked=%u\n",v->frame,v->pc,v->lines,v->skipped,v->level,v->checked);
    }
    uint64_t start=host_nanoseconds();
    v->probe=start-begin;
    if(original_frame) original_frame(u);
    v->front=host_nanoseconds()-start;
}
