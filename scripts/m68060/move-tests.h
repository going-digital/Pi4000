/* SPDX-License-Identifier: MPL-2.0 */
/* Independent MOVE effective-address model. Instructions and data are
 * guest big endian. D7.W is a known index throughout EA evaluation. */
static unsigned move_ea(unsigned ea,unsigned size,unsigned *next,uint32_t *a)
{
    unsigned reg=ea%8, step=(reg==7 && size==1) ? 2 : size;
    unsigned ext=*next;
    switch(ea/8) {
    case 2: return a[reg];
    case 3: a[reg]+=step; return a[reg]-step;
    case 4: a[reg]-=step; return a[reg];
    case 5: put_word(ext,0xffec); *next+=2; return a[reg]-20;
    case 6: put_word(ext,0x7210); *next+=2; return a[reg]+16+2*3;
    }
    switch(reg) {
    case 0: put_word(ext,0x6000); *next+=2; return 0x6000;
    case 1: descriptor_write(NULL,ext,0x16000); *next+=4; return 0x16000;
    case 2: put_word(ext,0x1000); *next+=2; return ext+0x1000;
    case 3: put_word(ext,0x7240); *next+=2; return ext+64+2*3;
    case 4:
        *next+=size==4 ? 4 : 2;
        if(size==4) descriptor_write(NULL,ext,0x81234567);
        else put_word(ext,0x80fe);
        return ext+(size==1);
    default: abort();
    }
}

static void move_tests(void)
{
    unsigned legal=0, illegal=0;
    const unsigned pc=0x10000;
    /* A blanket CCR mask used to clear X on CLR and MOVEQ. Both
     * instructions must carry X through to the next ADDX. */
    for(unsigned flags=0;flags<32;flags++) for(unsigned kind=0;kind<4;kind++) {
        cpu=(struct M68KState){.PC=pc,.SR=0x2700|flags,.PCR=M060_PCR_RESET};
        cpu.D[0].u32=0xffffffff;
        put_word(pc,kind==3 ? 0x7000 : 0x4200|(kind<<6));
        put_word(pc+2,0xd300); /* ADDX.B D0,D1 */
        step();
        assert(cpu.PC==pc+2 && !(cpu.D[0].u32&255) && cpu.SR==(0x2704|(flags&16)));
        step();
        assert(cpu.PC==pc+4 && cpu.D[1].u32==flags>>4);
        assert(cpu.SR==((flags&16) ? 0x2700 : 0x2704));
    }
    for(unsigned op=0x1000;op<0x4000;op++) {
        unsigned size=op<0x2000 ? 1 : op<0x3000 ? 4 : 2;
        unsigned src=op%64, dst=((op>>6)%8)*8+((op>>9)%8);
        unsigned next=pc+2, mask=UINT32_MAX>>(32-8*size);
        uint32_t a[8],d[8];
        cpu=(struct M68KState){.PC=pc,.SR=0x271f,.PCR=M060_PCR_RESET};
        for(unsigned i=0;i<8;i++) {
            cpu.A[i].u32=a[i]=0x20080+256*i;
            cpu.D[i].u32=d[i]=i==7 ? 0x55550003 : 0x89abcdefu^(op*12345u+i);
        }
        cpu.ISP.u32=a[7];
        if(src>60 || dst>57 || (size==1 && (src/8==1 || dst/8==1))) {
            /* Last word of fast RAM. An erroneous extension fetch
             * would access the adjacent non-RAM bus instead. */
            cpu.PC=0x08fffffe;
            uint8_t word[]={op>>8,op};
            assert(transfer(NULL,cpu.PC,word,2,true));
            descriptor_write(NULL,16,0x18000);
            unsigned before=io;
            step();
            assert(cpu.PC==0x18000 && !host_exec.fslw && before==io);
            assert(be(ram+a[7]-6)==0x08fffffe && be(ram+a[7]-2)>>16==16);
            illegal++;
            continue;
        }
        put_word(pc,op);
        unsigned value=0, address=0;
        if(src<16) value=(src<8 ? d[src] : a[src-8])&mask;
        else {
            unsigned from=move_ea(src,size,&next,a);
            if(src!=60) descriptor_write(NULL,from,0x80abcd12u^(op*39641u));
            for(unsigned j=0;j<size;j++) value=value*256+ram[from+j];
        }
        unsigned sr=cpu.SR;
        if(dst/8!=1) sr=(sr&~15u) | (value&(mask^(mask>>1)) ? 8 : value ? 0 : 4);
        if(dst<8) d[dst]=(d[dst]&~mask)|value;
        else if(dst<16) a[dst-8]=size==2 ? (uint32_t)(int32_t)(int16_t)value : value;
        else address=move_ea(dst,size,&next,a);
        step();
        unsigned got=0;
        if(address) for(unsigned j=0;j<size;j++) got=got*256+ram[address+j];
        if(cpu.PC!=next || cpu.SR!=sr || (address && got!=value) ||
           __builtin_memcmp(cpu.D,d,sizeof d) || __builtin_memcmp(cpu.A,a,sizeof a)) {
            fprintf(stderr,"MOVE %04x pc %x/%x sr %x/%x at %x data %x/%x\n",
                    op,cpu.PC,next,cpu.SR,sr,address,got,value);
            for(unsigned i=0;i<8;i++) if(cpu.D[i].u32!=d[i] || cpu.A[i].u32!=a[i])
                fprintf(stderr,"D%u %x/%x A%u %x/%x\n",i,cpu.D[i].u32,d[i],i,cpu.A[i].u32,a[i]);
            abort();
        }
        legal++;
    }
    printf("MOVE execution: %u legal and %u illegal opwords passed\n",legal,illegal);
}
