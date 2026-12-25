/* SPDX-License-Identifier: MPL-2.0 */
#include <sys/mman.h>
#include <inttypes.h>
#ifdef NDEBUG
#error Hosted regression checks require assertions
#endif
#include "host-platform.h"
#include "host-samples.h"
#include "aga/chipset.h"
#ifdef __linux__
#include "linux-io.h"
#endif
#include "native.c"
#include "thea_info.h"
#include "guest.inc"
bool m060_running;
uint32_t host_fault[3];
extern void m060_gateway(void), host_exception(void);
extern void host_execute(struct M68KState *,void *,uint32_t *);
void m060_service(struct m060_regs *regs,uint32_t op) { m060_armop(&host_exec,regs,op); }
enum { RAM=2<<20, ROM=0xf80000, SLOTS=1024, WORDS=8192 };
static struct M68KState cpu;
#ifdef CM5_060_HYBRID
#define HOST_CPU "68060 Hybrid (no MMU)"
enum { CAPACITY=65536 };
#else
#define HOST_CPU "68060 strict"
enum { CAPACITY=SLOTS };
#endif
static struct m060_slot slots[CAPACITY], *building;
enum { HOT_COUNT=CAPACITY/4 };
static struct m060_slot hot[HOT_COUNT];
static bool resident, automatic_rate;
/* Sixteenths of an instruction per chipset tick. The chip clocks
 * schedule the next deadline independently of CPU dispatch. */
static unsigned rate=1, quota=16, fraction, credit, span;
static unsigned allocate_slots(unsigned ticks)
{
    unsigned units=ticks*quota+fraction;
    fraction=units&15;
    return units>>4;
}
static bool ceiling,wall_clock;
static uint64_t frame_start;
static unsigned slot_count=SLOTS, cursor, wraps;
static struct m060_slot *scalar_slot(uint32_t pc)
{
    unsigned word=pc>>1;
    if(slot_count>SLOTS) word^=word>>16;
    return slots+(word&(slot_count-1));
}
static uint8_t ram[RAM], rom[524288], extrom[524288];
static bool extended_rom, reset_dfp;
static uint32_t *jit, *dest;
static unsigned mode_blocks, link_words;
static unsigned overlay, trace, irqs;
static uint64_t cycles, clocks, io, published;
static uint8_t *fast;
static unsigned fast_size=16u<<20;
static aga_t *aga;
extern void pf_finish_line(aga_t *);
void host_finish_line(aga_t *a)
{
    sample_area=RENDER;
    pf_finish_line(a);
    sample_area=CHIPSET;
}
static bool reports, complete;
static uint8_t *payload;
static size_t payload_size;
static uint32_t idle, wakes;
static uint8_t cia[2][16];
static unsigned timer[2][2], icr[2], imask[2];
#ifdef PI4000_LAB
#include "lab.inc"
#else
#define uplink 0
#endif
#ifdef __linux__
static void linux_vblank(void *user)
{
    /* Measure CPU and chipset work before presentation or host pacing.
     * Change the following frame allocation only at a chipset boundary. */
    if(automatic_rate && frame_start) {
        uint64_t work=host_nanoseconds()-frame_start;
        /* Reduce quickly on a missed frame and reclaim spare time in
         * quarter steps. Never borrow cycles from a future interrupt. */
        if(work>18000000) quota=quota>20 ? quota*4/5 : 16;
        else if(work<15000000 && quota<256) quota+=quota>252 ? 256-quota : 4;
        rate=(quota+15)/16;
    }
    sample_area=FRONTEND;
    int key=linux_frame(aga,!(icr[0]&8));
    sample_area=CHIPSET;
    if(automatic_rate) frame_start=host_nanoseconds();
    if(key>=0) {
        cia[0][12]=~((key<<1)|(key>>7));
        icr[0]|=8;
        if(imask[0]&8) aga_custom_wput(aga,0x9c,0x8008);
    }
}
#endif
/* Relative JOY0DAT fixture for the private SysInfo 4.4 PAL disk. */
static unsigned click_x,click_y;
static uint8_t mouse_x,mouse_y,click_down;
static void sysinfo_vblank(void *unused)
{
#ifdef __linux__
    linux_vblank(unused);
#endif
    unsigned f=aga_frame_count(aga);
    if(f>=950 && f<960) { mouse_x-=40; mouse_y-=40; }
    if(f>=980 && f<1000) {
        unsigned i=f-980;
        mouse_x+=click_x*(i+1)/20-click_x*i/20;
        mouse_y+=click_y*(i+1)/20-click_y*i/20;
    }
    click_down=f>=1030 && f<1036;
}
static void disk_index(void *user, int drive)
{
    icr[1]|=16;
    if(imask[1]&16) aga_custom_wput(aga,0x9c,0xa000);
}
static unsigned reload(unsigned b,unsigned t)
{
    uint8_t *v=&cia[b][4+t*2];
    return 1+v[0]+256*v[1];
}
static void tick(void)
{
    for(unsigned b=0;b<2;b++) {
        for(unsigned t=0;t<2;t++) {
            uint8_t *cr=&cia[b][14+t];
            if(!(*cr&1) || (*cr&32)) continue;
            if(timer[b][t]>1) --timer[b][t];
            else {
                timer[b][t]=reload(b,t);
                if(*cr&8) *cr&=~1;
                icr[b]|=1<<t;
                if(icr[b]&imask[b]) aga_custom_wput(aga,0x9c,b ? 0xa000 : 0x8008);
            }
        }
    }
}
static uint32_t history[32];
static unsigned past;
static void log_history(void)
{
    for(unsigned i=0;i<32;i++) fprintf(stderr,"%08x%c",history[(past+i)%32],i%8==7?'\n':' ');
}
static void stop(const char *why)
{
    fprintf(stderr,"%s at %08x opcode %04x\n",why,host_exec.pc,host_exec.op);
    fprintf(stderr,"cycles=%" PRIu64 " io=%" PRIu64 " irq=%u frames=%u sr=%x\n",cycles,io,irqs,aga_frame_count(aga),cpu.SR);
    log_history();
    exit(2);
}
/* Single-instruction MMU exits always return through the gateway. */
void EMIT_ChainExit(struct TranslatorContext *ctx,uint32_t fix) { EMIT_LocalExit(ctx,fix); }
#include "host-chain.h"
#include "host-cadence.h"
static enum host_link_mode emitting;
static void host_publish_code(uint32_t *buf,unsigned n)
{
    /* Calls to the kernel exception entry need a full host pointer.
     * Branch to a local veneer, keeping all other fixup distances. */
    if(n>WORDS) stop("translation overflow");
    unsigned body=n;
    for(unsigned i=0;i<body;i++) {
        if (buf[i]==msr_imm(3,7,7) || buf[i]==msr_imm(3,6,7)) buf[i]=nop();
        if (buf[i]==blr(2)) {
            if(n>WORDS-5) stop("veneer overflow");
            uintptr_t addr=(uintptr_t)host_exception;
            buf[i]=0x94000000|(n-i);
            buf[n++]=mov64_immed_u16(2,addr&65535,0);
            for(unsigned j=1;j<=3;j++) buf[n++]=movk64_immed_u16(2,(addr>>(16*j))&65535,j);
            buf[n++]=0xd61f0040; /* br x2 */
        } else if ((buf[i]&0xfffffc1f)==0xd63f0000) stop("unbound helper");
    }
    if(coalesce) {
        assert(n<WORDS/2 && buf[n-1]==bx_lr());
        if(link_words && emitting==DIRECT) buf[n-1]=b(link_words-(n-1));
    }
    n=m060_route(buf,n,WORDS,(uintptr_t)m060_gateway);
    if(!n || (coalesce && n>=WORDS/2)) stop("unsupported memory operation");
    if (link_words && emitting==CHAIN) n=host_chain_exit(buf,n);
    /* No native links enter scalar code. Retire the entire scalar
     * generation before reusing a single word. Regions live separately. */
    if(building) {
        assert(!link_words && n<=WORDS);
        if(cursor+n>SLOTS*WORDS) {
            struct m060_slot current=*building;
            __builtin_memset(slots,0,sizeof slots);
            __builtin_memset(hot,0,sizeof hot);
            *building=current;
            cursor=0;
            wraps++;
        }
        building->code=dest=jit+cursor;
        cursor+=n;
    }
    profile.code_bytes+=4*n;
    unsigned adapter=(link_words && emitting==CHAIN) ? link_words : 0;
    size_t extent=(adapter>n ? adapter : n)*sizeof(*dest);
    host_writable(dest,extent);
    if (link_words && emitting==CHAIN) {
        /* The chain targets this adapter just before the second fragment.
         * Direct C dispatch starts one word later with w12 already loaded. */
        dest[link_words-1]=add_immed(12,9,0);
        profile.code_bytes+=4;
    }
    __builtin_memcpy(dest,buf,n*4);
    host_executable(dest,extent,n,adapter);
    /* In differential mode the guest must see the same counter as
     * single stepping. Decimal formatting has data-dependent timing. */
    if(mode_blocks!=2 || !coalesce) published++;
}
static bool published_now;
static bool publish(struct m060_slot *s,uint32_t pc)
{

    published_now=true;
    unsigned op=host_exec.op;
    if(op==0x4e70) stop("guest RESET");
    if((op>>12)==6 || (op&0xf0f8)==0x50c8 || op==0x4e72) {
        s->code=NULL;
        return true;
    }
    if(slot_count>SLOTS) building=s;
    else s->code=dest=jit+(s-slots)*WORDS;
    block("mmu_host",NULL,host_exec.fetched/2);
    building=NULL;
    return true;
}
static uint32_t be(const uint8_t *p) { return (uint32_t)p[0]<<24|p[1]<<16|p[2]<<8|p[3]; }
static bool transfer(void *bus,uint32_t a,uint8_t *bytes,uint32_t n,bool write)
{
    if(!n || n>fast_size) return false;
    /* Only the compiled-in SM47 guest can see this microsecond counter. */
    if(wall_clock && !write && n==4 && (a==0xde7ff0 || a==0xde7ff4)) {
        uint32_t value=a==0xde7ff4 ? 1000000 : host_nanoseconds()/1000;
        for(unsigned i=0;i<4;i++) bytes[i]=value>>(24-8*i);
        return true;
    }
    /* Optional read-only guest file with big-endian size prefix. */
    if(payload && !write && a>=0x40000000 && a-0x40000000<payload_size &&
       n<=payload_size-(a-0x40000000)) {
        __builtin_memcpy(bytes,payload+(a-0x40000000),n);
        return true;
    }
    /* Host suite only. MMULib no longer exposes the boot payload aperture
     * after SetPatch. A tagged request in identity-mapped Fast RAM copies
     * one bounded chunk into a guest-allocated buffer. No host paths. */
    if(payload && reports && write && n==4 && a==0xdff1fc) {
        unsigned addr=be(bytes);
        if(addr>=0x08000000 && addr-0x08000000<=fast_size-12) {
            uint8_t *req=fast+(addr-0x08000000);
            if(be(req)==0x50424631) {
                unsigned offset=be(req+4), size=be(req+8);
                if(size && size<=65536 && size<=fast_size-(addr-0x08000000)-12 &&
                   offset<=payload_size-4 && size<=payload_size-4-offset) {
                    __builtin_memcpy(req+12,payload+4+offset,size);
                    __builtin_memset(req,0,4);
                }
                return true;
            }
        }
    }
    /* Byte writes from the AmigaDOS test reporter only. */
    if(reports && a==0xdff1fe && write && n==1) {
#ifdef PI4000_LAB
        if(lab_active)lab_report(*bytes);
#endif
        if(payload && *bytes==5) { complete=true; return true; }
        if(*bytes==2 && payload)
            fprintf(stderr,"report frame=%u cycles=%" PRIu64 "\n",aga_frame_count(aga),cycles);
        putchar(*bytes);
        fflush(stdout);
        return true;
    }
    if(n==4 && a>=NIC_BASE && a<NIC_BASE+NIC_LIMIT && (uplink || getenv("M68060_TEST_NET"))) {
        if(write) guest_write(a-NIC_BASE,((uint32_t)bytes[0]<<24)|(bytes[1]<<16)|(bytes[2]<<8)|bytes[3]);
        if(!uplink) simulated_service();
        if(!write) {
            uint32_t v=a==NIC_BASE+FIXTURE ? (uplink==2 ? 2 : !uplink) : guest_read(a-NIC_BASE);
            for(unsigned i=0;i<4;i++)bytes[i]=v>>(24-8*i);
        }
        return true;
    }
    if(!write && n==4 && a>=THEA_BASE && a<THEA_BASE+4*INFO_WORDS && !(a&3)) {
        static struct thea_info info;
        unsigned index=(a-THEA_BASE)/4;
        if(!index) thea_init(&info,68060,1,(uint32_t)published,1,THEA_VERSION);
        for(unsigned i=0;i<4;i++) bytes[i]=info.words[index]>>(24-8*i);
        return true;
    }
    if(a>=0x08000000 && a-0x08000000<=fast_size-n) {
        if(write) __builtin_memcpy(fast+(a-0x08000000),bytes,n);
        else __builtin_memcpy(bytes,fast+(a-0x08000000),n);
        return true;
    }
    if(extended_rom && a>=0xe00000 && a<0xe80000 && n<=0xe80000-a) {
        if(!write) __builtin_memcpy(bytes,extrom+a-0xe00000,n);
        return true;
    }
    if(a>=ROM && a<0x1000000 && n<=0x1000000-a) {
        if(!write) __builtin_memcpy(bytes,rom+a-ROM,n);
        return true;
    }
    if(a<RAM && n<=RAM-a) {
        if(write) __builtin_memcpy(ram+a,bytes,n);
        else if(overlay && a+n<=sizeof rom) __builtin_memcpy(bytes,rom+a,n);
        else __builtin_memcpy(bytes,ram+a,n);
        return true;
    }
    /* AROS probes absent Zorro III configuration space and motherboard
     * RAM below Fast RAM. Return open bus without aliasing low memory. */
    if((a>=0xff000000 && a<0xff010000) || (a>=0x01000000 && a<0x08000000) ||
       (a>=RAM && a<ROM) || (a>=0x08000000+fast_size && a<0x10100000)) {
        ++io;
        if((a>>12)==0xbfd || (a>>12)==0xbfe) {
            unsigned reg=(a>>8)&15, bank=(a>>12)&1;
            uint8_t *c=cia[bank];
            overlay=0;
            if(n>1) {
                if(!write) __builtin_memset(bytes,0xff,n);
                if(!bank && !(a&1)) bytes++;
            }
            if(write) {
                c[reg]=bytes[0];
                if(reg==13) {
                    if(c[reg]&128) imask[bank]|=c[reg]&31;
                    else imask[bank]&=~c[reg];
                }
                if(reg==14 || reg==15) {
                    if(c[reg]&16) timer[bank][reg-14]=reload(bank,reg-14);
                    c[reg]&=~16;
                }
                if(reg==5 || reg==7) {
                    unsigned t=(reg-5)/2;
                    if(!(c[14+t]&1)) timer[bank][t]=reload(bank,t);
                    if(c[14+t]&8) c[14+t]|=1;
                }
                if(bank && reg==1) aga_disk_cia_prb(aga,c[reg]);
            } else if(reg>=8 && reg<=10) {
                uint32_t tick=bank ? clocks/227 : aga_frame_count(aga);
                bytes[0]=tick>>(8*(reg-8));
            } else if(reg>=4 && reg<=7) {
                unsigned t=(reg-4)/2;
                uint16_t value=timer[bank][t]-1;
                bytes[0]=value>>((reg&1)*8);
            } else if(reg==13) {
                bytes[0]=icr[bank]|((icr[bank]&imask[bank])?128:0);
                icr[bank]=0;
            } else if(!bank && reg==0) {
                uint8_t bits;
                bytes[0]=c[reg]|0xfc;
#ifdef PI4000_LAB
                if(mouse_buttons&1)bytes[0]&=~64;
                if(joy_fire)bytes[0]&=~128;
#endif
#ifdef __linux__
                if(controls.buttons&1) bytes[0]&=~64;
                if(controls.fire) bytes[0]&=~128;
#endif
                if(click_down) bytes[0]&=~64;
                if(aga_disk_cia_pra(aga,&bits)) bytes[0]=(bytes[0]&~0x3c)|(bits&0x3c);
            } else bytes[0]=c[reg];
            return true;
        }
        if(a>=0xdff000 && a<0xe00000) {
            if(n!=1 && n!=2 && n!=4) return false;
            uint32_t v=0;
            if(write) {
                for(unsigned i=0;i<n;i++) v=(v<<8)|bytes[i];
                aga_write(aga,a,v,n);
            } else {
                v=aga_read(aga,a,n);
                if(click_x && a==0xdff00a && n==2) v=mouse_x|(mouse_y<<8);
#ifdef __linux__
                if(n==2) {
                    if(!click_x && a==0xdff00a && controls.mouse) v=controls.x|(controls.y<<8);
                    if(a==0xdff00c && controls.pad) v=controls.joy;
                    if(a==0xdff016 && (controls.buttons&2)) v&=~0x400;
                }
#endif
#ifdef PI4000_LAB
                if(lab_active && n==2) {
                    if(a==0xdff00a)v=mx|(my<<8);
                    if(a==0xdff00c)v=joystick;
                    if(a==0xdff016 && (mouse_buttons&2))v&=~0x400;
                }
#endif
                for(unsigned i=0;i<n;i++) bytes[i]=v>>(8*(n-1-i));
            }
            return true;
        }
        if(!write) __builtin_memset(bytes,0xff,n);
        return true;
    }
    fprintf(stderr,"unmapped %c %08x\n",write?'W':'R',a);
    return false;
}
/* Descriptor walks must never acknowledge device interrupts. */
static bool descriptor_ram(uint32_t a)
{
    return a<=RAM-4 || (a>=0x08000000 && a<=0x08000000+fast_size-4);
}
static bool descriptor_read(void *bus,uint32_t a,uint32_t *value)
{
    uint8_t bytes[4];
    if(!descriptor_ram(a) || !transfer(bus,a,bytes,4,false)) return false;
    *value=be(bytes);
    return true;
}
static bool descriptor_write(void *bus,uint32_t a,uint32_t value)
{
    uint8_t bytes[]={value>>24,value>>16,value>>8,value};
    return descriptor_ram(a) && transfer(bus,a,bytes,4,true);
}
static unsigned swap(unsigned sr) { return (sr&~3)|((sr&1)<<1)|((sr&2)>>1); }
static void execute(struct m060_slot *slot)
{
    uint32_t r[44]={0};
    for(unsigned i=0;i<8;i++) {
        r[i]=cpu.D[i].u32; r[8+i]=cpu.A[i].u32;
        __builtin_memcpy(r+28+i*2,&cpu.FP[i].u64,8);
    }
    r[16]=cpu.PC;
    r[20]=cpu.FPSR; r[21]=cpu.FPIAR; r[22]=(swap(cpu.SR)<<16)|cpu.FPCR;
    r[24]=cpu.CACR; r[25]=cpu.USP.u32; r[26]=cpu.ISP.u32;
    host_fault[0]=0;
    m060_running=true;
    host_execute(&cpu,slot->code,r);
    m060_running=false;
    for(unsigned i=0;i<8;i++) {
        cpu.D[i].u32=r[i]; cpu.A[i].u32=r[8+i];
        __builtin_memcpy(&cpu.FP[i].u64,r+28+i*2,8);
    }
    cpu.PC=r[16]; cpu.SR=swap(r[22]>>16);
    cpu.FPSR=r[20]; cpu.FPIAR=r[21]; cpu.FPCR=r[22]&65535;
    cpu.CACR=r[24]; cpu.USP.u32=r[25]; cpu.ISP.u32=r[26];
    host_exec.exception=host_fault[0];
    host_exec.first=host_fault[1]; host_exec.second=host_fault[2];
}
#include "host-blocks.h"
static bool condition(unsigned cond)
{
    unsigned sr=cpu.SR;
    bool n=sr&8,z=sr&4,v=sr&2,c=sr&1;
    bool tests[]={true,!c&&!z,!c,!z,!v,!n,n==v,!z&&n==v};
    return tests[cond>>1]^(cond&1);
}
static bool flow(struct m060_exec *e)
{
    uint32_t pc=e->pc;
    unsigned op=e->op, cond=(op>>8)&15;
    if(op==0x4e72 && !e->trace) {
        if(!e->supervisor) e->exception=32;
        else {
            cpu.SR=m060_window(e,pc+2,2)&SR_ALL;
            if(!(cpu.SR&SR_S)) {
                cpu.ISP.u32=cpu.MSP.u32=cpu.A[7].u32;
                cpu.A[7].u32=cpu.USP.u32;
            }
            cpu.PC+=4;
            idle=1;
        }
        return true;
    }
    if((op&0xf0f8)==0x50c8) {
        uint32_t *d=&cpu.D[op&7].u32;
        cpu.PC=pc+4;
        if(!condition(cond)) {
            *d=(*d&0xffff0000)|(((*d&65535)-1)&65535);
            if((*d&65535)!=65535) cpu.PC=pc+2+(int16_t)m060_window(e,pc+2,2);
        }
        return true;
    }
    if((op>>12)==6) {
        int32_t delta=(int8_t)op;
        if(!delta) delta=(int16_t)m060_window(e,pc+2,2);
        else if(delta==-1) delta=m060_window(e,pc+2,4);
        if(cond==1) {
            uint32_t ret=pc+e->fetched;
            uint8_t data[]={ret>>24,ret>>16,ret>>8,ret};
            cpu.A[7].u32-=4;
            if(m060_operand(e,cpu.A[7].u32,data,4,M060_WRITE))
                cpu.PC=pc+2+delta;
            return true;
        }
        cpu.PC=condition(cond) ? pc+2+delta : pc+e->fetched;
        return true;
    }
    return false;
}
#include "host-resident.h"
static void step(void)
{
    struct m060_exec *e=&host_exec;
    bool defer_irq=e->inhibit_irq;
    if(!credit && !ceiling) {
        if(span) cycles+=span-1;
        if((++cycles&7)==0) {
            clocks+=8;
            sample_area=CHIPSET;
            aga_run_cycles(aga,8);
            sample_area=CPU_LOOP;
#ifdef PI4000_LAB
            if(!(cycles&2047))service_host();
#endif
            if(payload && !(clocks & ((1u<<28)-1)))
                fprintf(stderr,"progress frame=%u cycles=%" PRIu64 " pc=%08x\n",aga_frame_count(aga),cycles,cpu.PC);
        }
        if(cycles%5==0) tick();
        unsigned aga_due=8-cycles%8, cia_due=5-cycles%5;
        span=resident ? (aga_due<cia_due ? aga_due : cia_due) : 1;
        credit=allocate_slots(span);
    }
    int ipl=aga_get_ipl(aga);

#ifdef CM5_060_HYBRID
    bool pending=ipl==7 || ipl>(int)((cpu.SR&SR_IPL)>>SRB_IPL);
    if(resident && idle && !pending && !defer_irq && !trace) {
        /* STOP has no bus cycles. Go directly to the next device event. */
        credit=0;
        return;
    }
    if(resident && !idle && !defer_irq && !e->depth && !trace &&
       !(cpu.SR&(SR_T0|SR_T1)) && !(cpu.TCR&0x8000) &&
       !pending) {
        unsigned granted=credit;
        unsigned used=persistent(ceiling ? 64 : credit);
        if(used) {
            profile.resident_ops+=used;
            if(ceiling) return;

            credit-=used;
            /* A partial dispatch stopped at an unsupported instruction.
             * Skip the repeated resident probe. Preserve the outer ROM
             * reset check and never cross a newly allocated tick. */
            if(used>=granted || cpu.PC==ROM+0xdc8 ||
               cpu.PC==sentinel || !resident_bytes(cpu.PC,2,false) || (cpu.PC&1)) return;
        }
    }
#endif
    if(!ceiling) --credit;
    m060_begin(e,&cpu);
    m060_compiling=true;
    history[past++%32]=cpu.PC;
    bool entered=ipl && !defer_irq && m060_interrupt(e,ipl);
    if(e->halted) stop("interrupt frame fault");
    /* Failed vector fetch can already have entered a valid access-error
     * handler. Start the next dispatch at that handler, not the old PC. */
    if(entered || e->fslw) {
        wakes+=idle;
        idle=0;
        irqs+=entered;
        return;
    }
    if(idle) return;
    profile.checked++;
    struct m060_slot *s=scalar_slot(cpu.PC);
    unsigned occupied=s->bytes, previous=s->pc;
    published_now=false;
    unsigned cost=384,word=0;
    uint64_t sample_begin=0;
    uint64_t stamp=0;
#ifdef CM5_060_HYBRID
    if(profile_path && resident && !(cpu.TCR&0x8000)) {
        const uint8_t *head=resident_bytes(cpu.PC,4,false);
        if(head) {
            word=load_data(head,2);
            if((checked_ops[word]&511)==511) sample_begin=host_nanoseconds();
        }
        if(head && head[0]==0xf2) {
            cost=fp_bucket(load_data(head,2),load_data(head+2,2));
            stamp=fp_clock(0,cost);
        }
    }
#endif
    bool run=m060_dispatch(e,s,M68K_GetINSNLength,publish);
    uint64_t decoded=sample_begin ? host_nanoseconds() : 0;
    if(profile_path && e->fetched) ++checked_ops[e->op];
    if (run) {
        ++profile.dispatch;
        profile.publish+=published_now;
        profile.displaced+=published_now && occupied && previous!=e->pc;
    }
    if(trace) fprintf(stderr,"%08x %04x sr=%04x sp=%08x\n",
                      e->pc,e->op,cpu.SR,cpu.A[7].u32);
    if(run) {
        if(!resident && mode_blocks && !trace && !defer_irq && s->code) {
            unsigned aga_due=8-(cycles%8), cia_due=5-(cycles%5);
            if(region(aga_due<cia_due ? aga_due : cia_due)) {
                m060_compiling=false;
                return;
            }
        }
        if(s->code) execute(s);
        else if(!flow(e)) stop("unhandled flow");
    }
    uint64_t executed=sample_begin ? host_nanoseconds() : 0;
    m060_compiling=false;
    if(trace && (e->fslw || e->exception)) fprintf(stderr,"exception=%x fslw=%x\n",e->exception,e->fslw);
    if(!m060_finish(e)) stop("halt");
    m060_evict(&e->cache,slots,slot_count);
    if(resident && e->cache.actions) m060_evict(&e->cache,hot,HOT_COUNT);
    if(mode_blocks) m060_evict(&e->cache,regions,SLOTS);
    if(cost<384) fp_charge(0,cost,stamp);
    if(sample_begin && e->fetched && word==e->op) {
        checked_cost[word].ns+=host_nanoseconds()-sample_begin;
        checked_cost[word].samples++;
        phase_cost[word].dispatch+=decoded-sample_begin;
        phase_cost[word].execution+=executed-decoded;
        phase_cost[word].builds+=published_now;
    }
}
#include "block-tests.h"
#include "resident-tests.h"
#include "payload-tests.h"
#include "coherency-tests.h"
#include "scheduled-tests.h"
#include "device-tests.h"
#include "move-tests.h"
#include "audit-tests.h"
#include "integer-tests.h"
#include "m060_block.h"
const uint8_t *m060_block_ram(uint32_t pa, unsigned bytes)
{
    if (host_exec.mmu.transfer != transfer || pa >= RAM || bytes > RAM - pa) return NULL;
    assert((pa & 4095) + bytes <= 4096);
    return ram + pa;
}
#include "dispatch-tests.h"
#include "matrix-tests.h"
static void reset_vectors(void)
{
    cpu.PCR=M060_PCR_RESET | (reset_dfp ? 1u<<M060_DFP_BIT : 0);
    cpu.SR=0x2700;
    cpu.PC=be(rom+4);
    cpu.ISP.u32=cpu.A[7].u32=be(rom);
    overlay=1;
}

/* Machine reset between instructions. Keep both RAM banks and DF0 mounted. */
static void warm_reset(void)
{
    chain_clear(&host_links);
    aga_reset(aga);
    __builtin_memset(cia,0,sizeof cia);
    __builtin_memset(timer,0,sizeof timer);
    __builtin_memset(icr,0,sizeof icr);
    __builtin_memset(imask,0,sizeof imask);
    cia[1][1]=0xff;
    credit=span=fraction=frame_start=0;
    if(automatic_rate) { rate=1; quota=16; }
    __builtin_memset(hot,0,sizeof hot);
    cursor=wraps=0;
    clocks=cycles=published=io=0;
    idle=wakes=irqs=past=0;
    coalesce=pending_pc=link_words=0;
    m060_running=m060_compiling=false;
    __builtin_memset(host_fault,0,sizeof host_fault);
    __builtin_memset(slots,0,sizeof slots);
    __builtin_memset(regions,0,sizeof regions);
    __builtin_memset(&cpu,0,sizeof cpu);
    __builtin_memset(&host_exec,0,sizeof host_exec);
    host_exec.mmu.transfer=transfer;
    host_exec.mmu.read32=descriptor_read;
    host_exec.mmu.write32=descriptor_write;
    reset_vectors();
}

static void reset_test(void)
{
    uint8_t data=0xa5;
    ram[0x1000]=0x5a;
    assert(transfer(NULL,0x08000000,&data,1,true));
    /* Deny both the trap stack and the ensuing access-error stack.
     * A double fault must halt dispatch until machine reset. */
    descriptor_write(NULL,0x1800,0);
    cpu=(struct M68KState){.SR=SR_S,.TCR=0x8000,.SRP=0x1800};
    cpu.A[7].u32=0x9000;
    m060_begin(&host_exec,&cpu);
    host_exec.exception=0x80;
    assert(!m060_finish(&host_exec) && host_exec.halted);
    assert(cpu.A[7].u32==0x9000);
    host_exec.depth=1;
    host_exec.mmu.root[0]=0x12340000;
    slots[0].code=regions[0].code=jit;
    overlay=0;
    warm_reset();
    assert(!cpu.TCR && !host_exec.mmu.tcr && !host_exec.mmu.root[0]);
    assert(!host_exec.halted && !host_exec.depth && !slots[0].code && !regions[0].code);
    assert(cpu.PCR==M060_PCR_RESET && cpu.SR==0x2700 && overlay);
    data=0;
    assert(transfer(NULL,0x08000000,&data,1,false));
    assert(ram[0x1000]==0x5a && data==0xa5);
    assert(transfer(NULL,0xff001000,&data,1,true));
    assert(transfer(NULL,0x07001000,&data,1,true));
    assert(ram[0x1000]==0x5a);
    assert(transfer(NULL,0xff001000,&data,1,false) && data==0xff);
    data=0;
    assert(transfer(NULL,0x07001000,&data,1,false) && data==0xff);
    puts("warm reset passed");
}

#ifdef __linux__
static int test_frontend(void)
{
    aga_config_t cfg={.render=1,.blit_immediate=1};
    aga=aga_create(ram,RAM,&cfg);
    if(!aga) return 2;
    linux_io_test();
    uint8_t data[2];
    assert(transfer(NULL,0xdff00a,data,2,false) && data[0]==4 && data[1]==255);
    assert(transfer(NULL,0xdff00c,data,2,false) && data[0]==0 && data[1]==3);
    assert(transfer(NULL,0xbfe001,data,1,false) && !(data[0]&0xc0));
    assert(transfer(NULL,0xdff016,data,2,false) && !(data[0]&4));
    data[0]=0x88;
    assert(transfer(NULL,0xbfed01,data,1,true));
    linux_vblank(NULL);
    linux_vblank(NULL); /* An unread key must not be overwritten. */
    assert(transfer(NULL,0xbfec01,data,1,false) && data[0]==0xbf);
    assert(transfer(NULL,0xbfed01,data,1,false) && data[0]==0x88);
    linux_vblank(NULL);
    assert(transfer(NULL,0xbfec01,data,1,false) && data[0]==0xbe);
    puts("Linux framebuffer, PCM recovery, CIA and joystick registers passed");
    return 0;
}
#endif

int main(int argc,char **argv)
{
    if(argc==2 && !__builtin_strcmp(argv[1],"model")) {
        puts(HOST_CPU);
        return 0;
    }
#ifdef __linux__
    /* Reuse the regression loader and the same write-protected DF0 path. */
    char *live_args[]={argv[0],"rom",NULL,"-","1",NULL,NULL};
    bool live=argc>1 && !__builtin_strcmp(argv[1],"live");
    if(live) {
        if((argc!=3 && argc!=4) || !getenv("M68060_FB") || getenv("M68060_CAPTURE")) {
            fputs("Set M68060_FB, then use host live kick.rom [df0.adf]\n",stderr);
            return 2;
        }
        live_args[2]=argv[2];
        live_args[5]=argv[3];
        argc+=2;
        argv=live_args;
    }
    if(argc==2 && !__builtin_strcmp(argv[1],"audio-test")) return linux_audio_test();
    if(argc==2 && !__builtin_strcmp(argv[1],"io-test")) return test_frontend();
#endif
    bool stores=argc==2 && !__builtin_strcmp(argv[1],"stores");
    ceiling=argc==2 && !__builtin_strcmp(argv[1],"ceiling");
    bool differential=ceiling || (argc==2 && !__builtin_strcmp(argv[1],"resident-test"));
#ifndef CM5_060_HYBRID
    if(differential) return 2;
#endif
    bool test=differential || stores || (argc==2 && !__builtin_strcmp(argv[1],"blocks"));
    bool fault_probe=argc==3 && !__builtin_strcmp(argv[1],"fault");
    reports=argc==6 && !__builtin_strcmp(argv[1],"suite");
    if(!test && !fault_probe && !reports && !((argc==3 && !__builtin_strcmp(argv[1],"ref")) ||
         (argc>=4 && argc<=6 && !__builtin_strcmp(argv[1],"rom")))) {
        fprintf(stderr,"usage: host blocks | host stores | host fault fault.bin | host ref ref.bin | host rom kick.rom new.ppm [frames [df0.adf]] | host suite kick.rom new.ppm frames df0.adf\n");
        return 2;
    }
    char *end=NULL;
    const char *memory=getenv("M68060_FAST_MB");
    if(memory) {
        unsigned long mb=strtoul(memory,&end,10);
        if(*end || (mb!=16 && mb!=32 && mb!=64 && mb!=128)) return 2;
        fast_size=mb<<20;
    }
    unsigned long frames=argc>4 ? strtoul(argv[4],&end,10) : 280;
    if((end && *end) || frames<1 || frames>(reports && getenv("M68060_PAYLOAD") ? 5000000 : 10000)) return 2;
    unsigned long boots=1;
    if(reports && getenv("M68060_BOOTS")) {
        boots=strtoul(getenv("M68060_BOOTS"),&end,10);
        if(*end || !boots || boots>10000) return 2;
    }
    if(reports && getenv("M68060_PAYLOAD")) {
        if(boots!=1) return 2;
        FILE *f=fopen(getenv("M68060_PAYLOAD"),"rb");
        if(!f || fseek(f,0,SEEK_END)) return 2;
        long len=ftell(f);
        if(len<=0 || len>(128<<20) || fseek(f,0,SEEK_SET)) return 2;
        payload_size=len+4;
        payload=malloc(payload_size);
        if(!payload || fread(payload+4,1,len,f)!=(size_t)len || fclose(f)) return 2;
        for(int i=0;i<4;i++) payload[i]=len>>(24-8*i);
    }
    if(!test && getenv("M68060_DFP")) {
        if(__builtin_strcmp(getenv("M68060_DFP"),"1")) return 2;
        reset_dfp=true;
    }
    bool raw=fault_probe || !__builtin_strcmp(argv[1],"ref");
    unsigned base=0x10000;
    size_t n=0;
    if(!test) {
        FILE *f=fopen(argv[2],"rb");
        if(!f) return 2;
        n=fread(raw ? ram+base : rom,1,sizeof rom,f);
        if(!raw) {
            if(n==sizeof rom/2) {
                /* The 256 KiB part appears twice in the ROM window. */
                __builtin_memcpy(rom+n,rom,n);
            } else if(n!=sizeof rom) return 2;
            else {
                /* Board order: optional extension before the main bank. */
                size_t more=fread(extrom,1,sizeof extrom,f);
                if(more && more!=sizeof extrom) return 2;
                if(more) {
                    extended_rom=true;
                    for(size_t i=0;i<sizeof rom;i++) {
                        uint8_t byte=rom[i]; rom[i]=extrom[i]; extrom[i]=byte;
                    }
                }
            }
        }
        if(fgetc(f)!=EOF || ferror(f) || n<32) return 2;
        fclose(f);
    }
    const char *blocks=test ? "verify" : getenv("M68060_BLOCKS");
    if(blocks && !differential) {
        if(!__builtin_strcmp(blocks,"verify")) mode_blocks=2;
        else if(!__builtin_strcmp(blocks,"1")) mode_blocks=1;
        else return 2;
        if(!getenv("M68060_CPU_RATE")) atexit(block_stats);
    }
    if(raw) sentinel=base+be(ram+base+8);
    /* The block suite switches bank sizes while testing all four boundaries. */
    fast=calloc(1,test ? (128u<<20) : fast_size);
    if(!fast) { perror("Fast RAM"); return 2; }
    if(differential || (!test && !raw && !getenv("M68060_LEGACY_CACHE"))) slot_count=CAPACITY;
    const char *speed=getenv("M68060_CPU_RATE");
    if(speed && !differential) {
        if(slot_count==SLOTS || mode_blocks==2 || getenv("M68060_LINK")) return 2;
        resident=true;
#ifdef __linux__
        if((live || getenv("M68060_CAPTURE")) && !__builtin_strcmp(speed,"auto"))
            automatic_rate=true;
        else
#endif
        {
            if(!strcmp(speed,"16")) rate=16;
            else if(!strcmp(speed,"32")) rate=32;
            else if(speed[0]>='1' && speed[0]<='8' && !speed[1]) rate=speed[0]-'0';
            else return 2;
            quota=rate*16;
        }
        mode_blocks=0;
        fprintf(stderr,"Hybrid resident JIT rate=%s\n",speed);
    }
    jit=host_allocate((mode_blocks ? 2 : 1)*SLOTS*WORDS*4);
    if(jit==MAP_FAILED) { perror("JIT allocation"); return 2; }
    aga_config_t cfg={.render=1,.blit_immediate=1};
    extern int aga_disk_ndrives;
    aga_disk_ndrives=1;
    aga=aga_create(ram,RAM,&cfg);
    if(!aga) return 2;
    cia[1][1]=0xff;
    aga_hooks_t hooks={.disk_index=disk_index};
#ifdef __linux__
    if(!raw && !test) {
        linux_start();
        hooks.frame_done=linux_vblank;
    }
#endif
    const char *click=getenv("M68060_SYSINFO_CLICK");
    if(click) {
        if(raw || test || reports || sscanf(click,"%u,%u",&click_x,&click_y)!=2 ||
           !click_x || click_x>640 || click_y>400) return 2;
        hooks.frame_done=sysinfo_vblank;
    }
    if(getenv("M68060_CADENCE")) {
        capacity=40000;
        events=calloc(capacity,sizeof *events);
        trace_out=fopen(getenv("M68060_CADENCE"),"wx");
        if(!events || !trace_out || atexit(flush_trace)) return 2;
        original_frame=hooks.frame_done;
        hooks.frame_done=record_frame;
    }
    aga_set_hooks(aga,&hooks);
    if(argc==6) {
        static uint8_t disk[901120];
        FILE *in=fopen(argv[5],"rb");
        if(!in || fread(disk,1,sizeof disk,in)!=sizeof disk || fgetc(in)!=EOF ||
           ferror(in) || fclose(in) || aga_disk_insert(aga,0,disk,sizeof disk,1)) return 2;
    }
    __m68k_state=&cpu;
    host_exec.mmu.transfer=transfer;
    host_exec.mmu.read32=descriptor_read;
    host_exec.mmu.write32=descriptor_write;
#ifdef CM5_060_HYBRID
    for(unsigned cond=0;cond<16;cond++)
        for(unsigned sr=0;sr<16;sr++)
            if(m060_branch_taken(cond,swap(sr))) taken_mask[cond]|=1u<<sr;
#endif
    profile_start();
#ifdef __linux__
    /* HOME exits inside linux_frame, before a finite run returns. */
    if((live || trace_out) && profile_path) atexit(profile_end);
    atexit(linux_finish);
#endif
    if(test) {
#ifdef CM5_060_HYBRID
        if(ceiling) { ceiling_test(); wall_test(); return 0; }
        if(differential) { resident_tests(); return 0; }
#endif
        if(stores) { store_bench(); return 0; }
        matrix_tests();
        dispatch_tests();
        block_tests(4096);
        block_tests(8192);
        coherency_tests(4096);
        coherency_tests(8192);
        scheduled_tests(4096);
        scheduled_tests(8192);
        device_tests(4096);
        device_tests(8192);
        move_tests();
        audit_tests();
        integer_tests();
        field_tests();
        reset_test();
        payload_tests();
        return 0;
    }
    if(raw && (be(ram+base)>=n || be(ram+base+8)>=n || n<80 ||
               be(ram+base+4)>n-80)) return 2;
    if(raw) {
        cpu.PCR=M060_PCR_RESET;
        cpu.SR=0x2700;
        cpu.PC=base+be(ram+base);
        cpu.ISP.u32=cpu.A[7].u32=RAM-256;
    } else reset_vectors();
    trace=getenv("TRACE")!=NULL;
    /* A fixed-size baseline keeps even an overnight run bounded. */
    size_t bytes=AGA_OUT_W*AGA_OUT_H*sizeof(uint32_t);
    uint32_t *baseline=boots>1 ? malloc(bytes) : NULL;
    if(boots>1 && !baseline) return 2;
    unsigned long first=boots;
    bool rom_update=getenv("M68060_ROMUPDATE")!=NULL;
    if(rom_update && (!reports || be(rom+12)!=0x00280044 ||
                      __builtin_strcmp(getenv("M68060_ROMUPDATE"),"1"))) return 2;
#ifdef PI4000_LAB
    if(getenv("M68060_UPLINK")){
        if(getenv("M68060_TEST_NET") || !mac_start(!strcmp(getenv("M68060_UPLINK"),"loopback")))return 2;
        uplink=!strcmp(getenv("M68060_UPLINK"),"loopback") ? 2 : 1;
        atexit(mac_stop);
    }
    if(getenv("P4LAB_KEY")){
        if(!loop_start(getenv("P4LAB_KEY")))return 2;
        lab_active=1;
    }
#else
    if(getenv("P4LAB_KEY")||getenv("M68060_UPLINK"))return 2;
#endif
    uint64_t limit=(payload ? frames*72000ULL : 1000000000ULL)*rate;
#ifdef __linux__
    if(live) { frames=0x7fffffff; limit=UINT64_MAX; }
#endif
boot:
    for(uint64_t i=0;i<limit && aga_frame_count(aga)<frames && !complete;i++) {
        if(raw && cpu.PC==base+be(ram+base+8)) {
            unsigned start=base+be(ram+base+4);
            assert(start<RAM-80 && cpu.D[0].u32==0);
            puts(fault_probe ? "Fault060/1" : "Reference060/1");
            for(unsigned j=0;j<20;j++) printf("%08X\n",be(ram+start+4*j));
            fprintf(stderr,"%" PRIu64 " instructions, %" PRIu64 " translations\n",i,published);
            return 0;
        }
        /* Allow one Kickstart 40.68 ColdReboot trampoline for SetPatch.
         * Leave unexpected RESETs fatal, even on subsequent boots. */
        if(rom_update && cpu.PC==ROM+0xdc8 && (cpu.SR&0x2000) &&
           be(rom+0xdc8)==0x4e704ed0) {
            rom_update=false;
            fprintf(stderr,"ROM update reset frames=%u\n",aga_frame_count(aga));
            warm_reset();
            putchar(5);
            goto boot;
        }
        step();
    }
    if(raw) stop("reference timeout");
    if(getenv("M68060_BOOTS"))
        fprintf(stderr,"boot cycles=%" PRIu64 " irq=%u frames=%u wakes=%u jit=%" PRIu64 " pc=%08x\n",
                cycles,irqs,aga_frame_count(aga),wakes,published,cpu.PC);
    fprintf(stderr,"wakes=%u\n",wakes);
    const uint32_t *fb=aga_framebuffer(aga);
    if(!fb) stop("missing framebuffer");
    if(baseline) {
        if(boots==first) __builtin_memcpy(baseline,fb,bytes);
        else if(__builtin_memcmp(baseline,fb,bytes)) stop("warm boot framebuffer mismatch");
    }
    if(boots>1) {
        if(!wakes || aga_frame_count(aga)!=frames) return 1;
        fprintf(stderr,"reset frames=%lu tcr=%04x pcr=%08x\n",frames,cpu.TCR,cpu.PCR);
        warm_reset();
        putchar(4);
        boots--;
        goto boot;
    }
    free(baseline);
#ifdef __linux__
    linux_finish();
    frame_ns=host_nanoseconds()-start_ns;
    linux_stats(fast_size,(mode_blocks ? 2 : 1)*SLOTS*WORDS*4);
    if(linux_capture()) fb=linux_capture();
#endif
    {
        FILE *out=fopen(argv[3],"wbx");
        if(!out) return 2;
        fprintf(out,"P6\n%d %d\n255\n",AGA_OUT_W,2*AGA_OUT_H);
        for(unsigned row=0;row<2*AGA_OUT_H;row++)
          for(unsigned i=row/2*AGA_OUT_W;i<(row/2+1)*AGA_OUT_W;i++)
            for(int n=16;n>=0;n-=8) fputc(fb[i]>>n,out);
        if(ferror(out) || fclose(out)) return 2;
    }
    fprintf(stderr,"cycles=%" PRIu64 " irq=%u frames=%u pc=%08x\n",cycles,irqs,aga_frame_count(aga),cpu.PC);
#ifdef __linux__
    if(!live)
#endif
        profile_end();
    return !wakes || (!complete && aga_frame_count(aga)!=frames);
}
