/* SPDX-License-Identifier: MPL-2.0 */
static const struct { uint16_t op, vector; } matrix[]={
#include "matrix.inc"
};

/* Big-endian operands, with D7.W=3 for the brief indexed modes in move_ea. */
static unsigned operand_value(unsigned at,unsigned size)
{
    unsigned v=0;
    while(size--) v=(v<<8)|ram[at++];
    return v;
}

static void seed_value(unsigned at,unsigned size,unsigned v)
{
    while(size) { ram[at+--size]=v; v>>=8; }
}

static unsigned arith_ref(unsigned l,unsigned r,unsigned mask,bool sub,
                          bool extend,bool cmp,unsigned *flags)
{
    unsigned x=extend && (*flags&16), sign=(mask>>1)+1;
    uint64_t rhs=(uint64_t)r+x;
    unsigned result=(sub ? l-rhs : l+rhs)&mask;
    bool carry=sub ? l<rhs : l+rhs>mask;
    bool overflow=(l^result)&(sub ? l^r : ~(l^r))&sign;
    *flags=(cmp ? *flags&16 : 16*carry)+carry+2*overflow+
           (result&sign ? 8 : !result && (!extend || (*flags&4)) ? 4 : 0);
    return result;
}

/* Optional replay on an independent interpreter. Record code, register
 * inputs, both operand locations and the observable result in hex. */
static void replay_registers(FILE *out)
{
    for(unsigned i=0;i<8;i++) fprintf(out," %x",cpu.D[i].u32);
    for(unsigned i=0;i<8;i++) fprintf(out," %x",cpu.A[i].u32);
}

static void extended_integer(unsigned op,unsigned t,FILE *out_file)
{
    const unsigned pc=0x10000;
    unsigned next=pc+2, line=op>>12, group=(op>>8)&15, fmt=(op>>6)&3;
    unsigned ea=op&63, r=op&7, reg=group>>1, flags=(unsigned[]){0,31,4,16}[t];
    unsigned d[8], a[8], at=0, size=1u<<fmt, expected=0, ignore=0;
    unsigned vec=0, format=0, stack=0, source_at=0;
    cpu=(struct M68KState){.PC=pc,.SR=0x2700|flags,.PCR=M060_PCR_RESET};
    for(unsigned i=0;i<8;i++) {
        cpu.D[i].u32=d[i]=(unsigned[]){0,~0u,0x80008080,0x7fff7f7f}[t]^(i*0x12341u);
        cpu.A[i].u32=a[i]=0x20000+i*256;
    }
    cpu.D[7].u32=d[7]=3;
    cpu.ISP.u32=a[7];
    put_word(pc,op);
    descriptor_write(NULL,pc+2,0);
    descriptor_write(NULL,pc+6,0);
    unsigned seed=(unsigned[]){0,~0u,0x80008080,0x7fff7f7f}[t];
    bool bit=!line && ((op&256) || group==8);
    bool chk=line==4 && (op&256) && fmt!=3;
    bool unary=line==4 && !(group&1) && (group<=6 || group==10);
    if(!line || unary || chk) {
        bool ccr=!line && ea==60 && !bit;
        bool test=line==4 && group==10 && fmt!=3;
        bool tas=line==4 && group==10 && fmt==3;
        unsigned imm=0;
        if(bit) size=ea<8 ? 4 : 1;
        if(chk) size=fmt==2 ? 2 : 4;
        if(tas) size=1;
        else if(unary && fmt==3) size=2;
        unsigned mask=~0u>>(32-size*8), sign=(mask>>1)+1;
        if(!line && !(op&256)) {
            imm=(unsigned[]){0x01010101,0xffffffff,0x80008080,0x7fff7f7f}[t];
            if(bit) imm=(unsigned[]){0,7,31,63}[t];
            unsigned bytes=size==4 && !bit ? 4 : 2;
            seed_value(next,bytes,imm);
            next+=bytes;
            imm&=mask;
        }
        unsigned v;
        if(ccr) v=flags;
        else if(ea<16) v=(ea<8 ? d[r] : a[r])&mask;
        else {
            at=move_ea(ea,size,&next,a);
            if(ea!=60) seed_value(at,size,seed);
            v=operand_value(at,size);
        }
        unsigned out=v;
        if(bit) {
            unsigned b=1u<<((op&256 ? d[reg] : imm)%(8*size));
            flags=(flags&~4u)|((v&b) ? 0 : 4);
            if(fmt==1) out^=b;
            if(fmt==2) out&=~b;
            if(fmt==3) out|=b;
        } else if(chk) {
            int32_t index=size==2 ? (int16_t)d[reg] : (int32_t)d[reg];
            int32_t bound=size==2 ? (int16_t)v : (int32_t)v;
            ignore=15;
            if(index<0 || index>bound) {
                vec=6; format=2;
                flags=(flags&16)|(index<0 ? 8 : 0);
                ignore=7;
            }
        } else if(!line && (group==4 || group==6 || group==12)) {
            unsigned value=arith_ref(v,imm,mask,group!=6,false,group==12,&flags);
            if(group!=12) out=value;
        } else if(!line) {
            out=group==0 ? v|imm : group==2 ? v&imm : v^imm;
            if(ccr) flags=out&31;
            else flags=(flags&16)+(out&sign ? 8 : !out ? 4 : 0);
        } else if(fmt==3 && !tas) {
            if(group==2) out=flags;
            else flags=v&31;
        } else if(group==0 || group==4) {
            out=arith_ref(0,v,mask,true,!group,false,&flags);
        } else {
            if(!test && !tas) out=group==2 ? 0 : ~v&mask;
            flags=(flags&16)+(out&sign ? 8 : !out ? 4 : 0);
            if(tas) out|=128;
        }
        if(at) expected=out;
        else if(!ccr && ea<8) d[r]=(d[r]&~mask)|out;
    } else if(line==12 && fmt) {
        unsigned *x=fmt==1 && (op&8) ? a+reg : d+reg;
        unsigned *y=op&8 ? a+r : d+r;
        unsigned tmp=*x; *x=*y; *y=tmp;
    } else if(line==9 || line==11 || line==13) {
        bool cmp=line==11, mem=op&8;
        unsigned mask=~0u>>(32-8*size), src=d[r]&mask, dst=d[reg]&mask;
        if(mem) {
            unsigned source=move_ea((cmp ? 24 : 32)+r,size,&next,a);
            at=move_ea((cmp ? 24 : 32)+reg,size,&next,a);
            source_at=source;
            seed_value(source,size,src);
            seed_value(at,size,dst);
        }
        unsigned result=arith_ref(dst,src,mask,line!=13,!cmp,cmp,&flags);
        if(mem) expected=cmp ? dst : result;
        else d[reg]=(d[reg]&~mask)|result;
    } else if(line==5 || op==0x4e76) {
        if(line==5) next+=r==2 ? 2 : r==3 ? 4 : 0;
        if(line==5 ? audit_cc(group,flags) : (flags&2)!=0) { vec=7; format=2; }
    } else if((op&0xfff0)==0x4e40) {
        vec=32+(op&15);
    } else if((op&0xfff8)==0x4848) {
        vec=4; next=pc;
    } else if((op&0xf1c0)==0x41c0 && ea>=16) {
        a[reg]=move_ea(ea,4,&next,a);
    } else if(((op&0xffc0)==0x4840 && ea>=16) || (op&0xff80)==0x4e80) {
        unsigned target=move_ea(ea,4,&next,a);
        if(op<0x4ec0) {
            at=a[7]-=4;
            size=4;
            expected=op<0x4e80 ? target : next;
        }
        if(op>=0x4e80) next=target;
    } else if((op&0xfff8)==0x4808 || (op&0xfff8)==0x4e50) {
        size=4;
        at=a[7]-=4;
        expected=a[r];
        a[r]=at;
        a[7]-=16;
        seed_value(next,op<0x4e00 ? 4 : 2,-16);
        next+=op<0x4e00 ? 4 : 2;
    } else if((op&0xfff8)==0x4e58) {
        source_at=a[r];
        descriptor_write(NULL,a[r],0x28000);
        a[7]=a[r]+4;
        a[r]=0x28000;
    } else if(op==0x4e71) {
        /* NOP */
    } else if(op==0x4e74 || op==0x4e75 || op==0x4e77) {
        source_at=a[7];
        if(op==0x4e77) {
            put_word(a[7],0x15);
            flags=0x15;
            a[7]+=2;
        }
        if(op==0x4e74) put_word(next,12);
        next=0x18000;
        descriptor_write(NULL,a[7],next);
        a[7]+=op==0x4e74 ? 16 : 4;
    } else if(line==4 && (op&0xfb80)==0x4880 && ea>=16) {
        /* One moving mask bit, including reversed predecrement order. */
        unsigned b=(r+t)%8;
        size=fmt==2 ? 2 : 4;
        put_word(next,1u<<(ea/8==4 ? 15-b : b));
        next+=2;
        at=move_ea(ea,size,&next,a);
        if(op&0x400) {
            seed_value(at,size,seed);
            d[b]=size==2 ? (int16_t)seed : seed;
        }
        expected=d[b]&(size==2 ? 65535 : ~0u);
    } else if(line==4 && ea<8 && (group==8 || group==9) && fmt) {
        if(fmt==1) d[r]=(d[r]<<16)|(d[r]>>16);
        else if(fmt==2) d[r]=(d[r]&0xffff0000)|(uint16_t)(int8_t)d[r];
        else d[r]=group==9 ? (int8_t)d[r] : (int16_t)d[r];
        int32_t v=fmt==2 ? (int16_t)d[r] : (int32_t)d[r];
        flags=(flags&16)+(v<0 ? 8 : !v ? 4 : 0);
    } else if(line==14) {
        unsigned kind=group&7, width=8, b=(r+1)%8;
        put_word(next,(kind&1 ? b<<12 : 0)|width);
        next+=2;
        size=1;
        at=move_ea(ea,size,&next,a);
        descriptor_write(NULL,at,seed);
        unsigned v=seed>>24;
        expected=v;
        if(kind==1) d[b]=v;
        if(kind==2) expected=v^255;
        if(kind==3) d[b]=(int8_t)v;
        if(kind==4) expected=0;
        if(kind==5) d[b]=v ? __builtin_clz(v)-24 : 8;
        if(kind==6) expected=255;
        if(kind==7) expected=v=d[b]&255;
        flags=(flags&16)+(v&128 ? 8 : !v ? 4 : 0);
    } else if(line==8 || line==12 || (op&0xffc0)==0x4800) {
        bool neg=line==4, mem=neg ? ea>=16 : op&8;
        unsigned in=(unsigned[]){0,0x12,0x99,0x50}[t], dst=0x45;
        unsigned srcsize=fmt==1 ? 2 : 1;
        size=fmt==2 ? 2 : 1;
        if(fmt==1) in|=0x0300;
        if(neg) reg=r;
        if(mem) {
            if(!neg) {
                unsigned from=move_ea(32+r,srcsize,&next,a);
                source_at=from;
                seed_value(from,srcsize,in);
            }
            at=move_ea(neg ? ea : 32+reg,size,&next,a);
            seed_value(at,size,neg ? in : dst);
        } else {
            cpu.D[r].u32=d[r]=in;
            if(r!=reg) cpu.D[reg].u32=d[reg]=dst;
            else dst=in;
        }
        unsigned result;
        if(fmt) {
            unsigned adj=t*0x101;
            put_word(next,adj);
            next+=2;
            if(fmt==1) { in+=adj; result=((in>>4)&240)|(in&15); }
            else result=((((in&240)<<4)|(in&15))+adj)&65535;
        } else {
            int l=neg ? 0 : (dst>>4)*10+(dst&15), rhs=(in>>4)*10+(in&15)+(flags>>4);
            int value=line==12 ? l+rhs : l-rhs;
            bool carry=value<0 || value>=100;
            value=(value+100)%100;
            result=(value/10)*16+value%10;
            flags=17*carry+(result ? 0 : flags&4);
            ignore=10;
        }
        if(mem) expected=result;
        else d[reg]=(d[reg]&~(size==1 ? 255u : 65535u))|result;
    } else { fprintf(stderr,"missing %04x\n",op); abort(); }
    if(vec) {
        stack=a[7]-8-2*format;
        descriptor_write(NULL,vec*4,0x18000);
        a[7]=stack;
    }
    if(out_file) {
        fprintf(out_file,"%x %x %x %x %x",op,t,cpu.SR,ignore,vec);
        replay_registers(out_file);
        unsigned inputs[]={pc,pc+4,pc+8,source_at,source_at+4,at,at+4};
        for(unsigned i=0;i<sizeof inputs/sizeof *inputs;i++)
            fprintf(out_file," %x %x",inputs[i],be(ram+inputs[i]));
    }
    run_at(pc);
    if(out_file) {
        fprintf(out_file," %x %x",cpu.PC,vec ? operand_value(stack,2) : cpu.SR);
        replay_registers(out_file);
        fprintf(out_file," %x %x %x %x\n",at,at ? size : 0,at ? operand_value(at,size) : 0,
                vec ? be(ram+stack+2) : 0);
    }
    bool ok=cpu.PC==(vec ? 0x18000 : next);
    unsigned sr=vec ? operand_value(stack,2) : cpu.SR;
    ok&=!((sr^(0x2700|flags))&~ignore);
    if(vec) ok&=be(ram+stack+2)==next && operand_value(stack+6,2)==format*4096+vec*4 &&
                (!format || be(ram+stack+8)==pc);
    for(unsigned i=0;i<8;i++) ok&=cpu.D[i].u32==d[i] && cpu.A[i].u32==a[i];
    if(at && !(vec && at>=stack && at<stack+12)) ok&=operand_value(at,size)==expected;
    if(!ok) {
        fprintf(stderr,"extended %04x t%u pc %x/%x sr %x/%x mem %x/%x vec %u stacked %x\n",
            op,t,cpu.PC,next,sr,flags,at ? operand_value(at,size) : 0,expected,vec,be(ram+stack+2));
        for(unsigned i=0;i<8;i++) if(cpu.D[i].u32!=d[i] || cpu.A[i].u32!=a[i])
            fprintf(stderr,"D%u %x/%x A%u %x/%x\n",i,cpu.D[i].u32,d[i],i,cpu.A[i].u32,a[i]);
        abort();
    }
}

/* Code ends immediately before an unmapped page. SR.T1 must not
 * replace a synchronous fault. Both roots map the vector and stack. */
static void priority_tests(unsigned p)
{
    static const struct { unsigned op, ext, vec, super; } cases[]={
        {0x7100,0,4,0}, {0x4afc,0,4,1}, {0x4848,0,4,1},
        {0xf380,0,11,0}, {0xffff,0,11,1}, {0xa012,0,10,0},
        {0xf400,0,4,0}, {0xf408,0,8,0}, {0x4e70,0,8,0},
        {0x4e7a,0,2,0}, {0x4e7b,0,2,1}, {0x4e72,0,2,0},
        {0x203c,0,2,1}, {0x3010,0,2,0}, {0x40d0,0,8,0},
        {0x4e7a,0x805,4,1}, {0x4e7a,0x805,8,0},
        {0x4e7b,0xfff,4,1}, {0x4e7b,0xfff,8,0},
        {0x4e7a,0x803,4,1}, {0x4e7b,0x804,4,1},
        {0x0e10,0x0800,8,0}, {0x4c10,0x0400,61,1},
    };
    descriptor_write(NULL,0x200,0x602);
    descriptor_write(NULL,0x600,0x802);
    for(unsigned i=0;i<4;i++) descriptor_write(NULL,0x800+4*i,i==2 ? 0 : i*p+1);
    m060_flush(&host_exec.mmu,true,true,0,false);
    for(unsigned i=0;i<sizeof cases/sizeof *cases;i++) {
        unsigned pc=2*p-(cases[i].ext ? 4 : 2), vec=cases[i].vec, sp=4*p-128;
        unsigned sr=0x8715|(cases[i].super ? 0x2000 : 0);
        cpu=(struct M68KState){.SR=sr,.PCR=M060_PCR_RESET|2,.SRP=0x200,.URP=0x200,
                               .TCR=p==4096 ? 0x8000 : 0xc000};
        cpu.A[0].u32=2*p;
        cpu.ISP.u32=sp;
        cpu.A[7].u32=cases[i].super ? sp : sp+64;
        descriptor_write(NULL,4*vec,p+4*vec);
        put_word(pc,cases[i].op);
        if(cases[i].ext) put_word(pc+2,cases[i].ext);
        run_at(pc);
        unsigned frame=sp-(vec==2 ? 16 : 8);
        if(cpu.PC!=p+4*vec || cpu.A[7].u32!=frame || be(ram+frame+2)!=pc ||
           operand_value(frame,2)!=sr || operand_value(frame+6,2)!=(vec==2 ? 0x4008 : vec*4)) {
            fprintf(stderr,"priority %04x %04x expected %u got pc %x sp %x frame %x %x\n",
                    cases[i].op,cases[i].ext,vec,cpu.PC,cpu.A[7].u32,be(ram+frame),be(ram+frame+4));
            abort();
        }
    }
    /* Odd PC takes address error even if its page cannot be translated.
     * An aligned PC in the same page instead takes instruction access. */
    for(unsigned odd=0;odd<=1;odd++) {
        unsigned pc=2*p+odd, vec=2+odd, sp=4*p-128;
        cpu=(struct M68KState){.SR=0xa715,.PCR=M060_PCR_RESET,.SRP=0x200,.URP=0x200,
                               .TCR=p==4096 ? 0x8000 : 0xc000};
        cpu.A[7].u32=cpu.ISP.u32=sp;
        descriptor_write(NULL,4*vec,p+4*vec);
        run_at(pc);
        unsigned frame=sp-(odd ? 12 : 16);
        assert(cpu.PC==p+4*vec && cpu.A[7].u32==frame && be(ram+frame+2)==pc);
        assert(operand_value(frame,2)==0xa715 && operand_value(frame+6,2)==(odd ? 0x200c : 0x4008));
        assert(be(ram+frame+8)==pc);
    }
    printf("%u-byte pages: exception priority passed\n",p);
}

static void matrix_tests(void)
{
    unsigned mode=mode_blocks;
    mode_blocks=0;
    const unsigned pc=0x10000, sp=0x28000;
    const char *path=getenv("M68060_REPLAY");
    FILE *out=path ? fopen(path,"wx") : NULL;
    if(path && !out) stop("cannot create matrix replay");
    unsigned words=0,traps=0;
    for(unsigned i=0;i<sizeof matrix/sizeof *matrix;i++) {
        unsigned op=matrix[i].op, vec=matrix[i].vector;
        if(!vec) {
            for(unsigned t=0;t<4;t++) extended_integer(op,t,out);
            words++;
            continue;
        }
        traps++;
        for(unsigned variant=0;variant<2;variant++) {
            bool super=variant && vec!=8;
            unsigned sr=(super ? 0x2000 : 0)|(variant ? 0x8700 : 0x71f);
            cpu=(struct M68KState){.PC=pc,.SR=sr,.PCR=M060_PCR_RESET|(variant<<1)};
            cpu.ISP.u32=sp;
            cpu.A[7].u32=super ? sp : sp+256;
            for(unsigned j=0;j<8;j++) {
                cpu.D[j].u32=0x33445500+j;
                if(j<7) cpu.A[j].u32=0x24000+16*j;
            }
            put_word(pc,op);
            descriptor_write(NULL,pc+2,variant ? ~0u : 0);
            descriptor_write(NULL,pc+6,variant ? ~0u : 0);
            descriptor_write(NULL,vec*4,0x18000+vec*4);
            run_at(pc);
            bool ok=cpu.PC==0x18000+vec*4 && be(ram+sp-6)==pc && be(ram+sp-2)>>16==vec*4 &&
                    be(ram+sp-8)>>16==sr && cpu.A[7].u32==sp-8 && (super || cpu.USP.u32==sp+256);
            for(unsigned j=0;j<8;j++) {
                ok&=cpu.D[j].u32==0x33445500+j;
                if(j<7) ok&=cpu.A[j].u32==0x24000+16*j;
            }
            if(!ok) {
                fprintf(stderr,"op %04x variant %u vector %u pc %08x stack %08x %08x\n",
                        op,variant,vec,cpu.PC,be(ram+sp-8),be(ram+sp-4));
                abort();
            }
        }
    }
    if(out && fclose(out)) stop("matrix replay write failed");
    assert(words==7022 && traps==11264);
    printf("Extended integer: %u primary words, %u cases passed\n",words,4*words);
    printf("Exception matrix: %u primary words, %u cases passed\n",traps,2*traps);
    priority_tests(4096);
    priority_tests(8192);
    mode_blocks=mode;
}
