/* SPDX-License-Identifier: MPL-2.0
 * Exercise the production exit emitter inside a revalidated Mac region.
 * Never chain beyond the bytes checked by region() or across a timer. */
#include "jit_chain.h"
#include <time.h>
enum host_link_mode { DIRECT, DISPATCH, CHAIN };
static enum host_link_mode link_mode;
static struct ChainCache host_links;
static volatile uint32_t host_epoch;
static struct {
    uint64_t beam_reads,beam_folded,button_reads,address_ops,native_masks,native_address;
    uint64_t direct_edges,dual_ram,reject_dropped,fp_check,fp_control,fp_disabled,fp_pending,fp_shadow,fp_special,fp_subnormal;
    uint64_t fp_single,fp_double,fp_round,fp_traps;
    uint64_t register_fast,ram_ops,ram_blocks,db_edges,diamonds,expanded_ticks;
    uint64_t short_budget,cold_block,unsupported_block,changed_code,unsafe_memory,fp_guard,fp_replay;
    uint64_t fused_builds,fused_ops,fused_fp,fused_nops,loop_edges;
    uint64_t memory_blocks, alu_ops, movem_ops;
    uint64_t dispatch, publish, displaced, code_bytes, regions, region_hits;
    uint64_t edge_checks, edge_stale, chained, extended_moves, stack_ops;
    uint64_t checked, resident_ops, native_ops, native_builds, loads, stores, branches;
    uint64_t attempts, primary, secondary, overflow, misses, blocked, conflicts;
} profile;
static const char *profile_path;
#include "host-fp-profile.h"
#ifdef CM5_060_HYBRID
#include "host-reject.h"
#endif
static uint64_t checked_ops[65536];
static struct fp_cost checked_cost[65536];
struct path_cost { uint64_t dispatch,execution,builds; };
static struct path_cost phase_cost[65536];
static bool legacy_dispatch;
static uint64_t start_ns,frame_ns;
static FILE *edge_trace;
static unsigned trace_left;

static void profile_start(void)
{
    const char *mode=getenv("M68060_LINK");
    if (mode) {
        if (!mode_blocks) stop("M68060_LINK needs M68060_BLOCKS");
        if (!strcmp(mode,"chain")) link_mode=CHAIN;
        else if (!strcmp(mode,"dispatch")) link_mode=DISPATCH;
        else if (strcmp(mode,"direct")) stop("unknown M68060_LINK");
    }
    fp_checked_only=getenv("M68060_CHECKED_FP")!=NULL;
    profile_path=getenv("M68060_PROFILE");
    legacy_dispatch=getenv("M68060_SM69_DISPATCH")!=NULL;
    const char *path=getenv("M68060_EDGES");
    if (path) {
        edge_trace=fopen(path,"wx");
        if (!edge_trace) stop("cannot create edge trace");
        trace_left=65536;
        fputs("frame,cycle,source,target,result\n",edge_trace);
    }
    if(profile_path && !getenv("M68060_NO_SAMPLES")) sample_start();
    start_ns=host_nanoseconds();
}

static void profile_end(void)
{
    uint64_t ns=host_nanoseconds()-start_ns;
    static bool finished;
    if(finished) return;
    finished=true;
    if (edge_trace) fclose(edge_trace);
    if (!profile_path) return;
#ifdef __linux__
    if(ns) fprintf(stderr,"Profile throughput %.2f fps\n",1e9*aga_frame_count(aga)/ns);
#endif
    FILE *f=fopen(profile_path,"wx");
    if (!f) stop("cannot create profile");
    fprintf(f,"{\"ns\":%" PRIu64 ",\"cycles\":%" PRIu64 ",\"frames\":%u",ns,cycles,aga_frame_count(aga));
    fprintf(f,",\"cpu\":\"%s\",\"slots\":%u,\"wraps\":%u,\"tc\":%u",
            HOST_CPU,slot_count,wraps,(unsigned)cpu.TCR);
#define FIELD(name) fprintf(f,",\"" #name "\":%" PRIu64,profile.name)
    fprintf(f,",\"cpu_rate\":%u",rate);
    fprintf(f,",\"cpu_sixteenths\":%u",quota);
    FIELD(edge_checks); FIELD(edge_stale); FIELD(chained); FIELD(extended_moves); FIELD(stack_ops);
    FIELD(checked); FIELD(resident_ops); FIELD(native_ops); FIELD(native_builds);
    FIELD(beam_reads); FIELD(beam_folded); FIELD(button_reads); FIELD(address_ops);
    FIELD(native_masks); FIELD(native_address);
    FIELD(direct_edges); FIELD(dual_ram); FIELD(reject_dropped); FIELD(fp_check); FIELD(fp_control); FIELD(fp_disabled);
    FIELD(fp_pending); FIELD(fp_shadow); FIELD(fp_special); FIELD(fp_subnormal);
    FIELD(fp_single); FIELD(fp_double); FIELD(fp_round); FIELD(fp_traps);
    FIELD(register_fast); FIELD(ram_ops); FIELD(ram_blocks); FIELD(db_edges);
    FIELD(diamonds); FIELD(expanded_ticks); FIELD(short_budget); FIELD(cold_block);
    FIELD(unsupported_block); FIELD(changed_code); FIELD(unsafe_memory); FIELD(fp_guard);
    FIELD(fp_replay);
    FIELD(fused_builds); FIELD(fused_ops); FIELD(fused_fp); FIELD(fused_nops); FIELD(loop_edges);
    FIELD(memory_blocks); FIELD(alu_ops); FIELD(movem_ops);
    FIELD(loads); FIELD(stores); FIELD(branches);
    FIELD(dispatch); FIELD(publish); FIELD(displaced); FIELD(code_bytes);
    FIELD(regions); FIELD(region_hits); FIELD(attempts); FIELD(primary);
    FIELD(secondary); FIELD(overflow); FIELD(misses); FIELD(blocked); FIELD(conflicts);
#undef FIELD
    if(frame_ns) fprintf(f,",\"frame_ns\":%" PRIu64,frame_ns);
    fprintf(f,",\"opcodes\":{");
    int comma=0;
    for(unsigned i=0;i<65536;i++) if(checked_ops[i]) {
        fprintf(f,"%s\"%04x\":%" PRIu64,comma?",":"",i,checked_ops[i]);
        comma=1;
    }
    fputc('}',f);
    fputs(",\"checked_cost\":{",f);
    comma=0;
    for(unsigned i=0;i<65536;i++) {
        struct fp_cost *c=&checked_cost[i];
        if(c->samples>=8)
            fprintf(f,"%s\"%04x\":[%" PRIu64 ",%" PRIu64 "]",comma++?",":"",i,c->samples,c->ns);
    }
    fputc('}',f);
#ifdef CM5_060_HYBRID
    fprintf(f,",\"legacy_dispatch\":%d,\"checked_phases\":{",legacy_dispatch);
    comma=0;
    for(unsigned i=0;i<65536;i++) {
        struct path_cost *c=&phase_cost[i];
        if(checked_cost[i].samples>=8)
            fprintf(f,"%s\"%04x\":[%" PRIu64 ",%" PRIu64 ",%" PRIu64 "]",
                    comma++?",":"",i,c->dispatch,c->execution,c->builds);
    }
    fputc('}',f);
    fputs(",\"reject_sites\":[",f);
    comma=0;
    for(unsigned i=0;i<REJECT_SLOTS;i++) {
        struct reject_site *s=&rejects[i];
        if(s->count) fprintf(f,"%s[\"%08x\",\"%08x\",%u,%u]",comma++?",":"",s->pc,s->words,s->kind,s->count);
    }
    fputc(']',f);
#endif
    fp_report(f);
    sample_end(f);
    fprintf(f,"}\n");
    if (fclose(f)) stop("cannot write profile");
}

/* Darwin reserves x18 and uses w12 for PC. The kernel emitter needs
 * x12 for the ARM entry, so move PC through w9 across this exit only.
 * Append after m060_route: cache accesses are native, never guest I/O. */
static unsigned host_chain_exit(uint32_t *buf, unsigned n)
{
    if (!n || n+64>=WORDS/2 || buf[n-1]!=bx_lr()) stop("unsafe chain exit");
    struct TranslatorContext out={.tc_CodePtr=buf+n-1,.tc_CodeEnd=buf+WORDS/2};
    EMIT(&out,add_immed(9,12,0),mov_immed_u16(12,1,0));
    emit_chain(&out,9);
    if (out.tc_CodePtr[-1]!=bx_lr()) stop("chain return");
    --out.tc_CodePtr;
    EMIT(&out,add_immed(12,9,0),bx_lr());
    return out.tc_CodePtr-buf;
}
