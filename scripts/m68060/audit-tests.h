/* SPDX-License-Identifier: MPL-2.0 */
/* Independent truth table in Motorola condition-code order. */
static bool audit_cc(unsigned cc,unsigned sr)
{
    bool c=sr&1,v=sr&2,z=sr&4,n=sr&8;
    const bool truth[]={true,false,!c&&!z,c||z,!c,c,!z,z,!v,v,!n,n,
                        n==v,n!=v,!z&&n==v,z||n!=v};
    return truth[cc];
}

static void audit_tests(void)
{
    const unsigned pc=0x10000, sp=0x20000;
    unsigned runs=0;
    for(unsigned op=0x5000;op<0x8000;op++) {
        bool db=(op&0xf0f8)==0x50c8, move=(op&0xf100)==0x7000;
        if(!db && !move && op>>12!=6) continue;
        unsigned reg=move ? (op>>9)&7 : op&7, cc=(op>>8)&15;
        put_word(pc,op);
        put_word(pc+2,0xfffe);
        put_word(pc+4,0x0010);
        for(unsigned flags=0;flags<32;flags++) {
            cpu=(struct M68KState){.PC=pc,.SR=0x2700|flags,.PCR=M060_PCR_RESET};
            cpu.ISP.u32=cpu.A[7].u32=sp;
            uint32_t d[8], next=pc+2, sr=cpu.SR, stack=sp;
            for(unsigned i=0;i<8;i++) d[i]=cpu.D[i].u32=0x71230000+(flags>>4);
            if(move) {
                d[reg]=(int8_t)op;
                sr=(sr&~15u)|(d[reg]>>31 ? 8 : !d[reg] ? 4 : 0);
            } else if(db) {
                next=pc+4;
                if(!audit_cc(cc,sr)) {
                    d[reg]=0x71230000|((d[reg]-1)&65535);
                    if((d[reg]&65535)!=65535) next=pc;
                }
            } else {
                int disp=(int8_t)op;
                unsigned ret=pc+(disp==0 ? 4 : disp==-1 ? 6 : 2);
                if(!disp) disp=-2;
                else if(disp==-1) disp=-131056;
                next=cc==1 || audit_cc(cc,sr) ? pc+2+disp : ret;
                if(cc==1) {
                    stack-=4;
                    put_word(stack,0xffff);
                }
            }
            step();
            assert(cpu.PC==next && cpu.SR==sr && cpu.A[7].u32==stack);
            if(stack!=sp) assert(be(ram+stack)==pc+((op&255)==0 ? 4 : (op&255)==255 ? 6 : 2));
            for(unsigned i=0;i<8;i++) assert(cpu.D[i].u32==d[i]);
            runs++;
        }
    }
    printf("MOVEQ, Bcc/BSR and DBcc: %u flag and register cases passed\n",runs);
    unsigned traps=0;
    for(unsigned op=0;op<65536;op++) {
        unsigned vec=0, ea=op%64;
        if(op>>12==10) vec=10;
        if((op&0xf138)==0x108 || op==0xcfc || op==0xefc ||
           ((op/64==3 || op/64==11 || op/64==19) &&
            ((ea>=16 && ea<24) || (ea>=40 && ea<60)))) vec=61;
        if((op&0xffd8)==0xf548 || op==0x4afc) vec=4;
        if((op&0xffe0)==0xf500 || (op&0xffb8)==0xf588 ||
           op==0x4e72 || op==0x4e7a || op==0x4e7b) vec=8;
        if(!vec) continue;
        unsigned sr=(vec==8 ? 0 : 0x2000)|0x71f;
        cpu=(struct M68KState){.PC=pc,.SR=sr,.PCR=M060_PCR_RESET};
        cpu.ISP.u32=sp;
        cpu.A[7].u32=vec==8 ? sp+256 : sp;
        put_word(pc,op);
        put_word(pc+2,0);
        put_word(pc+4,0);
        descriptor_write(NULL,vec*4,0x18000);
        step();
        if(cpu.PC!=0x18000 || be(ram+sp-6)!=pc || be(ram+sp-2)>>16!=vec*4 ||
           be(ram+sp-8)>>16!=sr || cpu.A[7].u32!=sp-8) {
            fprintf(stderr,"op %04x vector %u pc %08x stack %08x %08x\n",
                    op,vec,cpu.PC,be(ram+sp-8),be(ram+sp-4));
            abort();
        }
        traps++;
    }
    printf("Exception entry: %u primary words passed\n",traps);
}
