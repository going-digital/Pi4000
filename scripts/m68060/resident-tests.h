/* SPDX-License-Identifier: MPL-2.0 */
#ifdef CM5_060_HYBRID
#include "resident-fp-tests.h"
#include "fused-tests.h"
#include "mixed-tests.h"
#include "poll-tests.h"
/* Compare each eligible instruction with the independent checked path,
 * including condition codes, pre/post updates and big-endian memory. */
static void resident_tests(void)
{
    enum { pc=0x10000, data=0x2100 };
    unsigned checked=0;
    for(unsigned op=0;op<65536;op++) {
        bool plain_op=m060_plain(op,false);
        bool required=plain_op || m060_memory_move(op) || m060_short_branch(op);
        unsigned line=op>>12;
        bool alu=(op>>8)==0x4a || line==6 || !line || (op&0xf1c0)==0x41c0 || line==8 || line==9 || line==11 || line==12 || line==13;
        bool multi=(op&0xfb80)==0x4880 && !plain_op;
        if(!required && !alu && !multi && (op&0xffc0)!=0x4ec0 && !((op>>12)>=1 && (op>>12)<=3) && (op>>8)!=0x61 &&
           (op&0xf0f8)!=0x50c8 && (op&0xffc0)!=0x4e80 && op!=0x4e75) continue;
        put_word(pc,op);
        put_word(pc+2,plain_op ? 0xd081 : 4);
        put_word(pc+4,plain_op ? 0xb082 : 0x4e71);
        put_word(pc+6,0x4e71);
        if(multi || (op>>8)==8) put_word(pc+4,4);
        for(unsigned n=1;n<=(plain_op?3:1);n+=2) {
            put_word(pc+2,n==3 ? 0xd081 : plain_op ? 0x4e71 : multi ? 0x55aa : 4);
            if((multi || alu) && !plain_op) {
                unsigned ext=pc+((multi || (op>>8)==8) ? 4 : 2);
                if((op&63)==56) put_word(ext,data);
                if((op&63)==57) { put_word(ext,0); put_word(ext+2,data); }
            }
            struct M68KState start={.PC=pc,.PCR=M060_PCR_RESET,.SR=0x2700|(op&31)};
            for(unsigned i=0;i<8;i++) {
                start.D[i].u32=(0x81234007u*op)^(0x9abcdef0u*i);
                start.A[i].u32=data;
            }
            if(!required) start.D[0].u32=0;
            start.ISP.u32=data;
            uint8_t before[160],after[160];
            for(unsigned i=0;i<sizeof before;i++) before[i]=(op*37+i*67)&255;
            cpu=start;
            __builtin_memcpy(ram+data-80,before,sizeof before);
            if(!persistent(n)) {
                assert(!required && cpu.PC==pc && cpu.SR==start.SR);
                continue;
            }
            struct M68KState actual=cpu;
            __builtin_memcpy(after,ram+data-80,sizeof after);
            __builtin_memcpy(ram+data-80,before,sizeof before);
            cpu=start;
            cycles=0;
            for(unsigned i=0;i<n;i++) step();
            if(cpu.PC!=actual.PC || cpu.SR!=actual.SR ||
               __builtin_memcmp(cpu.D,actual.D,sizeof cpu.D) ||
               __builtin_memcmp(cpu.A,actual.A,sizeof cpu.A) ||
               __builtin_memcmp(after,ram+data-80,sizeof after)) {
                fprintf(stderr,"resident mismatch op=%04x n=%u sr=%04x/%04x pc=%08x/%08x\n",
                        op,n,actual.SR,cpu.SR,actual.PC,cpu.PC);
                abort();
            }
            checked++;
        }
    }
    checked+=resident_fp_tests();
    checked+=fused_tests();
    checked+=mixed_tests();
    if(!legacy_dispatch) checked+=poll_tests();
    checked+=resident_memory_tests();
    /* Prime a target, validate flags through a taken edge, reject stale
     * code and never run the destination across the instruction deadline. */
    put_word(pc,0x7001); put_word(pc+2,0x6604); put_word(pc+4,0x4e71);
    put_word(pc+8,0x5280); put_word(pc+10,0x4e71);
    cpu.PC=pc+8;
    assert(persistent(1)==1);
    cpu.PC=pc;
    assert(persistent(3)==3 && cpu.PC==pc+10 && cpu.D[0].u32==2 && profile.chained);
    cpu.PC=pc;
    assert(persistent(2)==2 && cpu.PC==pc+8 && cpu.D[0].u32==1);
    put_word(pc+8,0x7407);
    cpu.PC=pc;
    assert(persistent(3)==3 && cpu.D[2].u32==7 && profile.edge_stale);
    put_word(pc,0x7000);
    cpu.PC=pc;
    assert(persistent(3)==2 && cpu.PC==pc+4);
    /* Full extension and straddling opcode must take the checked path. */
    put_word(pc,0x2030); put_word(pc+2,0x0100);
    cpu.PC=pc;
    assert(!persistent(1) && cpu.PC==pc);
    put_word(pc+4094,0x203c);
    cpu.PC=pc+4094;
    assert(!persistent(1) && cpu.PC==pc+4094);
    /* Rewrite a hot target, exhaust the code arena, then return to it. */
    put_word(pc,0x7001); put_word(pc+2,0x4e71);
    cpu.PC=pc;
    assert(persistent(1)==1 && cpu.D[0].u32==1);
    cursor=SLOTS*WORDS;
    put_word(pc,0x7002);
    cpu.PC=pc;
    assert(persistent(1)==1 && cpu.D[0].u32==2 && wraps);
    put_word(pc,0x2080);
    cpu.PC=pc;
    cpu.A[0].u32=0xdff000;
    assert(!persistent(1) && cpu.PC==pc);
    cpu.A[0].u32=RAM-2;
    assert(!persistent(1) && cpu.PC==pc);
    /* Reject cross-bank MOVEM and predecrement with a base alias. */
    put_word(pc,0x48d0);
    put_word(pc+2,3);
    cpu.A[0].u32=RAM-4;
    put_word(RAM-4,0x1234);
    put_word(RAM-2,0x5678);
    assert(!persistent(1) && be(ram+RAM-4)==0x12345678);
    put_word(pc,0x48e0);
    put_word(pc+2,0x0080);
    assert(!persistent(1) && cpu.A[0].u32==RAM-4);
    put_word(pc,0x4cd8);
    put_word(pc+2,0xffff);
    assert(!persistent(1) && cpu.A[0].u32==RAM-4);
    cpu.A[0].u32=data;
    assert(persistent(1)==1 && cpu.A[0].u32==data+64);
    /* Never cache CIA reads or accelerate clear-on-read registers. */
    put_word(pc,0x1039);
    put_word(pc+2,0xbf);
    put_word(pc+4,0xe501);
    for(unsigned i=1;i<=2;i++) {
        cpu.PC=pc;
        timer[0][0]=i*256+1;
        assert(persistent(1)==1 && (cpu.D[0].u32&255)==i);
    }
    cpu.PC=pc;
    icr[0]=7;
    put_word(pc+4,0xed01);
    assert(!persistent(1) && icr[0]==7);
    /* Vary the interval between device events and check every deadline. */
    for(quota=16;quota<=512;quota++) {
        unsigned ticks=0,issued=0;
        fraction=0;
        for(unsigned i=1;i<=40;i++) {
            unsigned width=1+i%5;
            ticks+=width;
            issued+=allocate_slots(width);
            assert(issued==ticks*quota/16 && fraction==(ticks*quota)%16);
        }
    }
    quota=16;
    fraction=0;
    put_word(pc,0x60fe);
    cpu.PC=pc;
    assert(persistent(37)==37 && cpu.PC==pc);
    assert(profile.alu_ops && profile.movem_ops);
    printf("Hybrid resident differential passed %u cases\n",checked);
}
#endif

#ifdef CM5_060_HYBRID
/* No external guest, device accesses, interrupts or chip clocks. Only the
 * dispatch budget changes. Check every run, including the warm-up. */
static void ceiling_test(void)
{
    enum { pc=0x10000, data=0x20100, count=500000 };
    resident=true;
    for(unsigned mem=0;mem<=1;mem++) {
        unsigned end=pc;
        if(mem) { put_word(end,0x2010); end+=2; } /* move.l (a0),d0 */
        put_word(end,0x5280); end+=2;             /* addq.l #1,d0 */
        if(mem) { put_word(end,0x2080); end+=2; } /* move.l d0,(a0) */
        put_word(end,0x5387); end+=2;             /* subq.l #1,d7 */
        put_word(end,0x6600|((pc-end-2)&255)); end+=2;
        for(unsigned trial=0;trial<4;trial++) {
            cpu=(struct M68KState){.PC=pc,.PCR=M060_PCR_RESET,.SR=0x2700};
            cpu.A[0].u32=data;
            cpu.D[7].u32=count;
            put_word(data,0);
            put_word(data+2,0);
            uint64_t before=profile.checked+profile.resident_ops;
            unsigned ops=count*(3+2*mem);
            uint64_t start=host_nanoseconds();
            for(unsigned i=0;i<ops && cpu.PC!=end;i++) step();
            uint64_t ns=host_nanoseconds()-start;
            if(cpu.PC!=end || cpu.TCR || cpu.D[7].u32 || cpu.D[0].u32!=count ||
               (mem && be(ram+data)!=count) ||
               profile.checked+profile.resident_ops-before!=ops || !ns)
                stop("CPU ceiling mismatch");
            if(trial) printf("ceiling %s trial=%u ops=%u ns=%" PRIu64 " MIPS=%.3f\n",
                            mem?"memory":"register",trial,ops,ns,1e3*ops/ns);
        }
    }
}
#endif

#ifdef CM5_060_HYBRID
#include "wall.inc"
/* Same timed guest code and result checks as tests/cm5_speed.s on
 * CM5. Skip AmigaDOS setup. A bounded CPU-only run has no device ticks. */
static void wall_test(void)
{
    enum { pc=0x40000 };
    uint32_t done=be(wall_bin),buf=be(wall_bin+4),bad=be(wall_bin+8);
    assert(wall_bin_len<8192 && done<wall_bin_len && bad<wall_bin_len && buf<8192);
    __builtin_memcpy(ram+pc,wall_bin,wall_bin_len);
    cpu=(struct M68KState){.PC=pc+12,.PCR=M060_PCR_RESET,.SR=0x2700};
    cpu.A[7].u32=cpu.ISP.u32=0x80000;
    uint64_t blocks=profile.memory_blocks;
    wall_clock=true;
    for(unsigned i=0;i<20000000 && cpu.PC!=pc+done;i++) {
        if(cpu.PC==pc+bad || cpu.PC<pc || cpu.PC>=pc+wall_bin_len)
            stop("wall clock guest check");
        step();
    }
    wall_clock=false;
    if(cpu.PC!=pc+done || cpu.A[4].u32!=pc+buf+162 || (cpu.TCR&0x8000))
        stop("incomplete wall benchmark");
    printf("wall memory_blocks=%" PRIu64 "\nspeed\n",profile.memory_blocks-blocks);
    fwrite(ram+pc+buf,1,162,stdout);
}
#endif
