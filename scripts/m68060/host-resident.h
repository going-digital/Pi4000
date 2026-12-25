/* SPDX-License-Identifier: MPL-2.0
 * Hosted adaptation of Emu68 m060_persistent.h. The host ABI reserves
 * x18, uses w12 for PC, and represents RAM in guest byte order. */
#include "m060_block.h"
#ifdef CM5_060_HYBRID
_Static_assert(__builtin_offsetof(struct M68KState,D)==0 &&
               __builtin_offsetof(struct M68KState,A)==32 &&
               __builtin_offsetof(struct M68KState,PC)==76,"host_integer ABI");
extern unsigned host_integer(struct M68KState *,uint32_t *,uint32_t *,unsigned,unsigned,unsigned);
static unsigned taken_mask[16];

static struct m060_slot *hot_slot(uint32_t pc)
{
    return &hot[(pc>>1 ^ pc>>15)&(HOT_COUNT-1)];
}

static uint8_t *resident_bytes(uint32_t a,unsigned n,bool write)
{
    if(a>=0x08000000 && a-0x08000000<=fast_size-n) return fast+(a-0x08000000);
    if(a<=RAM-n && !overlay) return ram+a;
    if(!write && a>=ROM && a<=0x1000000-n) return rom+(a-ROM);
    return NULL;
}

#include "host-data.h"
#include "host-memory.h"
static bool host_move(unsigned op,const uint8_t *code,uint32_t *next)
{
    bool store=((op>>6)&7)>=2;
    unsigned line=op>>12, size=line==1 ? 1 : line==2 ? 4 : 2;
    unsigned mode=(op>>(store ? 6 : 3))&7;
    unsigned base=(op>>(store ? 9 : 0))&7;
    unsigned reg=store ? op&15 : ((op>>9)&7)|((op>>3)&8);
    unsigned delta=(size==1 && base==7) ? 2 : size;
    uint32_t a=cpu.A[base].u32;
    if(mode==4) a-=delta;
    if(mode==5) {
        if((cpu.PC&4095)>4092) return false;
        a+=(int16_t)((code[2]<<8)|code[3]);
        *next+=2;
    }
    if(a&(size-1)) return false;
    uint8_t *p=resident_bytes(a,size,store);
    if(!p) return false;
    unsigned mask=size==4 ? ~0u : size==2 ? 65535 : 255;
    uint32_t value=0;
    if(store) {
        value=(reg<8 ? cpu.D[reg].u32 : cpu.A[reg-8].u32)&mask;
        store_data(p,size,value);
        profile.stores++;
    } else {
        value=load_data(p,size);
        if(reg<8) cpu.D[reg].u32=(cpu.D[reg].u32&~mask)|value;
        else cpu.A[reg-8].u32=size==2 ? (uint32_t)(int32_t)(int16_t)value : value;
        profile.loads++;
    }
    if(mode==3 || mode==4) cpu.A[base].u32=mode==3 ? a+delta : a;
    if(store || reg<8) cpu.SR=(cpu.SR&~15u)|(!value ? SR_Z : value>(mask>>1) ? SR_N : 0);
    return true;
}

/* Decode from one already mapped guest page. Full-format indexed
 * extensions (including indirect addressing) always use the gateway. */
static bool extension(uint32_t *next,unsigned size,uint32_t *out)
{
    if((*next&~4095u)!=(cpu.PC&~4095u) || (*next&4095)+size>4096) return false;
    const uint8_t *p=resident_bytes(*next,size,false);
    if(!p) return false;
    *out=size==4 ? be(p) : p[0]*256+p[1];
    *next+=size;
    return true;
}

struct address_update { uint32_t *reg, value; };

static bool effective(unsigned ea,unsigned size,uint32_t *next,uint32_t *addr,
                      struct address_update *update)
{
    unsigned mode=ea>>3, r=ea&7;
    uint32_t base=cpu.A[r].u32, ext;
    if(mode>=2 && mode<=4) {
        unsigned delta=size==1 && r==7 ? 2 : size;
        if(mode!=2) {
            update->reg=&cpu.A[r].u32;
            update->value=mode==3 ? base+delta : base-delta;
        }
        *addr=mode==4 ? base-delta : base;
        return true;
    }
    if(mode==7 && r<=1) {
        if(!extension(next,r ? 4 : 2,&ext)) return false;
        *addr=r ? ext : (uint32_t)(int32_t)(int16_t)ext;
        return true;
    }
    if(ea==58 || ea==59) base=*next;
    else if(mode!=5 && mode!=6) return false;
    if(!extension(next,2,&ext)) return false;
    if(mode==5 || ea==58) *addr=base+(int16_t)ext;
    else {
        if(ext&0x100) return false;
        unsigned i=(ext>>12)&7;
        uint32_t index=ext&0x8000 ? cpu.A[i].u32 : cpu.D[i].u32;
        if(!(ext&0x800)) index=(int16_t)index;
        *addr=base+(index<<((ext>>9)&3))+(int8_t)ext;
    }
    return true;
}

#include "host-alu.h"
#include "host-extended.h"

/* Stage both EAs and any updates before the first visible change.
 * Leave a dependent destination EA to the checked implementation. */
static bool extended_move(unsigned op,uint32_t *next)
{
    unsigned line=op>>12, size=line==1 ? 1 : line==2 ? 4 : 2;
    unsigned src=op&63,dst=((op>>3)&56)|((op>>9)&7);
    if(dst>57 || src>60 || (size==1 && ((src>>3)==1 || (dst>>3)==1))) return false;
    if(src<16 && dst<8 && src<8) return false; /* native register block */
    uint32_t value,addr;
    struct address_update from={0},to={0};
    if(src<16) value=src<8 ? cpu.D[src].u32 : cpu.A[src-8].u32;
    else if(src==60) {
        if(!extension(next,size==4 ? 4 : 2,&value)) return false;
    } else {
        if(!effective(src,size,next,&addr,&from) || (addr&(size-1))) return false;
        const uint8_t *p=resident_bytes(addr,size,false);
        if(!p) {
            /* Only non-destructive CIA timer and TOD reads. Call the
             * same device handler, never cache its result. */
            uint8_t byte;
            if(dst>=8 || size!=1 || (addr&0xfffff0ff)!=0xbfe001 ||
               ((addr>>8)&15)<4 || ((addr>>8)&15)>10 ||
               !transfer(NULL,addr,&byte,1,false)) return false;
            value=byte;
        } else value=load_data(p,size);
    }
    uint32_t mask=size==1 ? 255 : size==2 ? 65535 : ~0u;
    value&=mask;
    if(dst>=16) {
        if(from.reg && ((dst&7)==(src&7) || (dst>>3)==6)) return false;
        if(!effective(dst,size,next,&addr,&to) || (addr&(size-1))) return false;
        uint8_t *p=resident_bytes(addr,size,true);
        if(!p) return false;
        store_data(p,size,value);
        profile.stores++;
    } else if(dst<8) cpu.D[dst].u32=(cpu.D[dst].u32&~mask)|value;
    else {
        if(from.reg==&cpu.A[dst-8].u32) return false;
        cpu.A[dst-8].u32=size==2 ? (uint32_t)(int32_t)(int16_t)value : value;
    }
    if(from.reg) *from.reg=from.value;
    if(to.reg) *to.reg=to.value;
    if(src>=16 && src!=60) profile.loads++;
    if(dst<8 || dst>=16) cpu.SR=(cpu.SR&~15u)|(!value ? SR_Z : value>(mask>>1) ? SR_N : 0);
    profile.extended_moves++;
    return true;
}

static bool stack_jump(unsigned op,uint32_t next)
{
    uint32_t sp=cpu.A[7].u32, target;
    if(sp&3) return false;
    if(op==0x4e75) {
        const uint8_t *p=resident_bytes(sp,4,false);
        if(!p || (p[3]&1)) return false;
        cpu.PC=be(p);
        cpu.A[7].u32=sp+4;
    } else {
        if((op>>8)==0x61) {
            uint32_t delta=(int8_t)op;
            if(!(op&255)) {
                if(!extension(&next,2,&delta)) return false;
                delta=(int16_t)delta;
            } else if((op&255)==255 && !extension(&next,4,&delta)) return false;
            target=cpu.PC+2+delta;
        } else {
            unsigned ea=op&63;
            struct address_update unused={0};
            if((ea>>3)!=2 && ea<40) return false;
            if(!effective(ea,4,&next,&target,&unused)) return false;
        }
        uint8_t *p=resident_bytes(sp-4,4,true);
        if(!p || (target&1)) return false;
        store_data(p,4,next);
        cpu.A[7].u32=sp-4;
        cpu.PC=target;
    }
    profile.stack_ops++;
    return true;
}

/* Reuse the same bounded scalar arena for native blocks. Block metadata
 * never aliases scalar entries, even when interrupted at a shorter budget. */
static unsigned host_native(uint32_t pc,const uint8_t *code,unsigned budget)
{
    unsigned limit=m060_block_limit(pc,budget);
    struct m060_slot *s=hot_slot(pc);
    if(!s->bytes || s->pc!=pc || __builtin_memcmp(code,s->image,s->bytes)) {
        struct m060_exec *e=&host_exec;
        e->pc=pc;
        __builtin_memset(e->image,0,sizeof e->image);
        __builtin_memcpy(e->image,code,2);
        unsigned n=m060_extend(e->image,code,limit,false);
        s->pc=pc;
        s->bytes=2*n;
        __builtin_memcpy(s->image,code,s->bytes);
        s->lines[0]=pc&~15u;
        s->lines[1]=s->lines[0]+16;
        building=s;
        coalesce=1;
        block("mmu_resident",NULL,n);
        coalesce=0;
        building=NULL;
        m060_compiling=false;
        profile.native_builds++;
    }
    unsigned n=s->bytes/2;
    if(n>budget) return 0;
    /* Resolve only already-published targets. No compilation, arena
     * wrap, mutation or device event can occur between validation and
     * exit. A failed guard leaves the branch to ordinary dispatch. */
    uint32_t end=pc+2*n, target=0, *entry=NULL;
    unsigned mask=0, extra=0;
    if(n+2<=budget && (end&4095)>=2*n) {
        unsigned op=code[2*n]*256+code[2*n+1];
        if(m060_short_branch(op)) {
            profile.edge_checks++;
            target=end+2+(int8_t)op;
            struct m060_slot *next=hot_slot(target);
            /* A link back through the whole prefix would repeatedly
             * enter the tail, starving the loop header of hot probes. */
            bool hides_header=target<pc && target+next->bytes==pc &&
                              budget>=6 && (target>>12)==(pc>>12);
            if(!hides_header && next->pc==target && next->bytes && n+1+next->bytes/2<=budget) {
                const uint8_t *p=resident_bytes(target,next->bytes,false);
                if(p && !__builtin_memcmp(p,next->image,next->bytes)) {
                    entry=next->code;
                    extra=next->bytes/2;
                    mask=taken_mask[(op>>8)&15];
                } else profile.edge_stale++;
            }
        }
    }
    unsigned result=host_integer(&cpu,s->code,entry,mask,target,swap(cpu.SR));
    cpu.SR=swap(result>>16);
    if(result&1) {
        end=target+2*extra;
        n+=extra;
        profile.branches++;
        profile.chained++;
    }
    if(cpu.PC!=end) stop("resident block exit");
    profile.native_ops+=n;
    return n+(result&1);
}

/* No speculative device accesses. Each store is followed by a fresh
 * instruction lookup. Stop before deadlines and any possible exception. */
#include "host-fused.h"
#include "host-poll.h"
static unsigned persistent(unsigned budget)
{
    unsigned used=0;
    while(used<budget) {
        uint32_t pc=cpu.PC,next=pc+2;
        if(pc&1) break;
        const uint8_t *code=resident_bytes(pc,2,false);
        if(!code) break;
        unsigned op=code[0]*256+code[1], count=1;
        if(m060_short_branch(op)) {
            if(m060_branch_taken((op>>8)&15,cpu.SR)) next+=(int8_t)op;
            cpu.PC=next;
            profile.branches++;
        } else if((op>>12)==6 && (op>>8)!=0x61 &&
                  (!(op&255) || (op&255)==255)) {
            uint32_t delta;
            if(!extension(&next,(op&255) ? 4 : 2,&delta) || (delta&1)) break;
            if(!(op&255)) delta=(int16_t)delta;
            cpu.PC=m060_branch_taken((op>>8)&15,cpu.SR) ? pc+2+delta : next;
            profile.branches++;
        } else if(!legacy_dispatch && (op==0x0c39 || op==0x0839 || op==0x4239 || op==0x4279)) {
            count=absolute_op(op,code,budget-used);
            if(!count) break;
        } else if(!legacy_dispatch && ((op&0xf1ff)==0xc0bc || (op&0xf1ff)==0xd1f9 ||
                  (op&0xf1ff)==0x91f9 || (op&0xf0f8)==0x5088 ||
                  (op&0xf1f8)==0xc188 || ((op&0x1c0)==0x1c0 &&
                  (op>>12==9 || op>>12==11 || op>>12==13)))) {
            unsigned batch=budget-used>=3 && ((op&0xf1ff)==0xc0bc ||
                          (op&0xf1ff)==0xd1f9 || (op&0xf1ff)==0x91f9) ?
                          fused_run(pc,code,budget-used) : 0;
            if(batch) count=batch;
            else if(address_op(op,&next) || data_alu(op,&next)) cpu.PC=next;
            else break;
        } else if((op>>8)==0xf2) {
            unsigned batch=op==0xf200 && budget-used>=3 ? fused_run(pc,code,budget-used) : 0;
            if(batch) count=batch;
            else if(op==0xf280 && !fp_checked_only && cpu.FPActive && cpu.FPFrame==0x6000 &&
                    !(cpu.PCR&(1u<<M060_DFP_BIT)) && (pc&4095)<=4092) {
                cpu.PC=pc+4;
                profile.fused_nops++;
                profile.branches++;
            } else if(!floating_op(op,next)) break;
        } else if(m060_memory_move(op)) {
            /* Avoid probing the larger cache for isolated short moves. */
            count=(budget-used>=6 || (budget-used>=3 && (pc&4095)<=4092 &&
                   (code[2]&0xf0)==0x50)) ? fused_run(pc,code,budget-used) : 0;
            if(!count && m060_direct_load(op)) count=memory_block(op,code,budget-used);
            if(!count) {
                if(!host_move(op,code,&next)) break;
                cpu.PC=next;
                count=1;
            }
        } else if(m060_plain(op,false)) {
            count=0;
            if(budget-used>=6 && ((op&0xf0f8)==0x5080 || (op&0xf1f8)==0xd080 ||
                                  (op&0xf1f8)==0x9080 || (op&0xf100)==0x7000 ||
                                  (op&0xf1f8)==0x8080 || (op&0xf1f8)==0xc080 ||
                                  (op&0xf1f8)==0xb180 || (op&0xf1f8)==0x2000))
                count=fused_run(pc,code,budget-used);
            if(!count) count=host_native(pc,code,budget-used);
            if(!count) {
                if(!data_alu(op,&next)) break;
                cpu.PC=next;
                count=1;
            }
        } else if((op>>12)>=1 && (op>>12)<=3) {
            unsigned batch=budget-used>=6 && ((op&0x1f8)==0x30 || (op&0x1f8)==0x180)
                           ? fused_run(pc,code,budget-used) : 0;
            if(batch) count=batch;
            else {
                if(!extended_move(op,&next)) break;
                cpu.PC=next;
            }
        } else if((op>>8)==0x4a || (op>>8)==8 || (op&0xf100)==0x0100) {
            /* BTST #bit,Dn followed by a short BEQ/BNE. Read both
             * words again before chaining, including writable Chip RAM. */
            if((op&0xfff8)==0x0800 && budget-used>=6 &&
               (count=fused_run(pc,code,budget-used))) {
                /* Direct test and both branch arms compiled. */
            } else if((op&0xfff8)==0x0800 && (pc&4095)<=4090 && budget-used>=2 &&
               !code[2] && (code[4]&0xfe)==0x66 && code[5] && !(code[5]&1)) {
                bool zero=!(cpu.D[op&7].u32&(1u<<(code[3]&31)));
                cpu.SR=(cpu.SR&~SR_Z)|(zero ? SR_Z : 0);
                cpu.PC=pc+6+(zero==(code[4]==0x67) ? (int8_t)code[5] : 0);
                profile.chained++;
                profile.branches++;
                count=2;
            } else { count=1; if(!resident_test_bits(op,next)) break; }
        } else if((op&0xfb80)==0x4880) {
            if(!move_multiple(op,&next)) break;
            cpu.PC=next;
        } else if((op&0xf1f8)==0xc140) {
            unsigned x=(op>>9)&7,y=op&7;
            uint32_t tmp=cpu.D[x].u32;
            cpu.D[x].u32=cpu.D[y].u32;
            cpu.D[y].u32=tmp;
            cpu.PC=next;
        } else if((op&0xffc0)==0x4ec0 || (op&0xf1c0)==0x41c0) {
            uint32_t target;
            struct address_update unused={0};
            unsigned ea=op&63;
            if(((ea>>3)!=2 && ea<40) || !effective(ea,4,&next,&target,&unused)) break;
            if((op&0xffc0)==0x4ec0) {
                if(target&1) break;
                cpu.PC=target;
                profile.branches++;
            } else {
                cpu.A[(op>>9)&7].u32=target;
                cpu.PC=next;
            }
        } else if(op==0x4e75 || (op>>8)==0x61 || (op&0xffc0)==0x4e80) {
            if(!stack_jump(op,next)) break;
        } else if((op&0xf0f8)==0x50c8) {
            uint32_t disp;
            if(!extension(&next,2,&disp) || (disp&1)) break;
            uint32_t *d=&cpu.D[op&7].u32;
            if(!m060_branch_taken((op>>8)&15,cpu.SR)) {
                *d=(*d&0xffff0000)|((*d-1)&65535);
                if((*d&65535)!=65535) next=pc+2+(int16_t)disp;
            }
            cpu.PC=next;
            profile.branches++;
        } else if(data_alu(op,&next)) cpu.PC=next;
        else break;
        history[past++%32]=pc;
        used+=count;
        /* With no device deadline a slice may yield early. Keep the
         * next dispatch on a block boundary instead of peeling a short tail.
         * Timed runs must consume the full chipset credit. */
        if(ceiling && (cpu.PC<=pc || (count>1 && budget-used<count))) break;
    }
    return used;
}
#endif
