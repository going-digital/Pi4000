/* SPDX-License-Identifier: MPL-2.0 */
/* Every accepted device read consumes its value. Drive faults through
 * the native gateway, guest format-4 frame and translated RTE. */
static struct {
    unsigned base, fail, reads[128], writes[128];
} device;
static bool consume(void *bus,uint32_t a,uint8_t *data,uint32_t n,bool write)
{
    if(a-device.base>=128) return transfer(bus,a,data,n,write);
    if(a==device.fail) return false;
    assert(a-device.base+n<=128);
    if(!transfer(bus,a,data,n,write)) return false;
    for(unsigned i=0;i<n;i++) {
        unsigned pos=a-device.base+i;
        if(write) ++device.writes[pos];
        else {
            ++device.reads[pos];
            ram[a+i]^=255;
        }
    }
    return true;
}

static void device_tests(unsigned p)
{
    const unsigned pc=p+256, sp=5*p-64, base=2*p, handler=pc+64;
    struct m060_exec *e=&host_exec;
    aga_reset(aga);
    descriptor_write(NULL,0x200,0x602);
    descriptor_write(NULL,0x600,0x802);
    for(unsigned i=0;i<5;i++) descriptor_write(NULL,0x800+i*4,i*p+1);
    descriptor_write(NULL,8,handler);
    put_word(handler,0x4e73);
    m060_flush(&e->mmu,true,true,0,false);
    e->mmu.transfer=consume;
    for(unsigned k=0;k<4;k++) {
        cpu=(struct M68KState){.PC=pc,.TCR=p==4096 ? 0x8000 : 0xc000,
            .SRP=0x200,.URP=0x200,.SR=0x2700,.PCR=M060_PCR_RESET};
        cpu.A[7].u32=cpu.ISP.u32=sp;
        cpu.A[0].u32=base;
        cpu.A[1].u32=base+4;
        __builtin_memset(&device,0,sizeof device);
        device.base=base;
        for(unsigned i=0;i<16;i++) descriptor_write(NULL,base+4*i,0x76543210+i);
        unsigned start=1,end=2,length=2;
        if(k==0) {
            put_word(pc,0x22d8); /* MOVE.L (A0)+,(A1)+ */
        } else if(k==1) {
            put_word(pc,0x23b0); /* MOVE.L ([A0]),([A1]) */
            put_word(pc+2,0x0151);
            put_word(pc+4,0x0151);
            descriptor_write(NULL,base,base+8);
            descriptor_write(NULL,base+4,base+12);
            length=6;
            end=4;
        } else if(k==2) {
            put_word(pc,0x4cd8); /* MOVEM.L (A0)+,D0-D7/A0-A6 */
            put_word(pc+2,0x7fff);
            length=4;
            end=15;
        } else {
            put_word(pc,0xb388); /* CMPM.L (A0)+,(A1)+ */
        }
        for(unsigned i=start;i<end;i++) {
            /* Full indirect accesses read source pointer, source data,
             * destination pointer, then write the destination. */
            device.fail=base+4*(k==1 && i<3 ? 3-i : i);
            step();
            if(cpu.PC!=handler) fprintf(stderr,"device case %u cycle %u PC %x\n",k,i,cpu.PC);
            assert(cpu.PC==handler && cpu.A[7].u32==sp-16 && e->depth==1);
            assert(be(ram+sp-8)==device.fail && cpu.A[0].u32==base);
            step();
            assert(cpu.PC==pc && cpu.A[7].u32==sp);
        }
        device.fail=0;
        step();
        assert(cpu.PC==pc+length && !e->depth);
        unsigned count=k==0 ? 4 : k==1 ? 12 : k==2 ? 60 : 8;
        for(unsigned i=0;i<128;i++) {
            assert(device.reads[i]==(i<count));
            assert(device.writes[i]==(k<2 && i>=count && i<count+4));
        }
        if(k<2) assert(be(ram+base+count)==0x76543210+2*k);
        if(k==2) {
            for(unsigned i=0;i<8;i++) assert(cpu.D[i].u32==0x76543210+i);
            for(unsigned i=1;i<7;i++) assert(cpu.A[i].u32==0x76543218+i);
            assert(cpu.A[0].u32==base+60);
        } else if(k!=1) assert(cpu.A[0].u32==base+4 && cpu.A[1].u32==base+8);
    }
    /* A destination fails after a destructive source read. The handler
     * itself faults on a second MOVE before returning to the first. */
    cpu.PC=pc;
    cpu.A[0].u32=base;
    cpu.A[1].u32=base+8;
    cpu.A[2].u32=base+16;
    cpu.A[3].u32=base+24;
    put_word(pc,0x2290); /* MOVE.L (A0),(A1) */
    put_word(handler,0x2692); /* MOVE.L (A2),(A3) */
    put_word(handler+2,0x4e73);
    put_word(handler+4,0x4e73);
    __builtin_memset(&device,0,sizeof device);
    device.base=base;
    device.fail=base+8;
    step();
    assert(cpu.PC==handler && e->depth==1);
    descriptor_write(NULL,8,handler+4);
    device.fail=base+24;
    step();
    assert(cpu.PC==handler+4 && e->depth==2);
    device.fail=0;
    for(unsigned i=0;i<4;i++) step();
    assert(cpu.PC==pc+2 && !e->depth);
    for(unsigned i=0;i<4;i++) {
        assert(device.reads[i]==1 && device.reads[16+i]==1);
        assert(device.writes[8+i]==1 && device.writes[24+i]==1);
    }
    /* MOVEM must retain its original address until the final load. */
    for(unsigned size=2;size<=4;size+=2) for(unsigned post=0;post<2;post++) {
        cpu.PC=pc;
        cpu.A[0].u32=base;
        put_word(pc,0x4c90+(size==4 ? 64 : 0)+post*8);
        put_word(pc+2,0x0300);
        descriptor_write(NULL,base,0x8001abcd);
        descriptor_write(NULL,base+4,0x12345678);
        step();
        assert(cpu.PC==pc+4);
        assert(cpu.A[0].u32==(post ? base+size*2 : size==4 ? 0x8001abcd : 0xffff8001));
        assert(cpu.A[1].u32==(size==4 ? 0x12345678 : 0xffffabcd));
    }
    /* A fault in the second page must preserve both the consumed
     * source and the committed part of the split destination. */
    put_word(pc,0x2290);
    for(unsigned split=1;split<=3;split++) {
        __builtin_memset(&device,0,sizeof device);
        device.base=3*p-64;
        device.fail=3*p;
        cpu.PC=pc;
        cpu.A[0].u32=device.base;
        cpu.A[1].u32=3*p-split;
        descriptor_write(NULL,device.base,0x12345678);
        for(unsigned pass=0;pass<2;pass++) {
            step();
            assert(cpu.PC==handler+4 && e->depth==1);
            assert(e->retry[0].count && e->retry[0].nread==1);
            step();
            assert(cpu.PC==pc);
        }
        device.fail=0;
        step();
        assert(cpu.PC==pc+2 && !e->depth && be(ram+3*p-split)==0x12345678);
        for(unsigned i=0;i<128;i++) {
            assert(device.reads[i]==(i<4));
            assert(device.writes[i]==(i>=64-split && i<68-split));
        }
    }
    /* A handler editing the displacement changes the instruction even
     * when its source address and primary opcode stay the same. */
    __builtin_memset(&device,0,sizeof device);
    device.base=base;
    device.fail=base+8;
    cpu.PC=pc;
    cpu.A[0].u32=base;
    cpu.A[1].u32=base+8;
    put_word(pc,0x2350); /* MOVE.L (A0),d16(A1) */
    put_word(pc+2,0);
    descriptor_write(NULL,base,0x12345678);
    step();
    assert(cpu.PC==handler+4 && e->depth==1);
    put_word(pc+2,4);
    step();
    step();
    assert(cpu.PC==pc+4 && !e->depth && device.reads[0]==2);
    assert(be(ram+base+12)==0xedcba987);
    /* Both predecrements must roll back before the second read is
     * retried. The original X contributes exactly once. */
    for(unsigned sub=0;sub<2;sub++) {
        __builtin_memset(&device,0,sizeof device);
        device.base=base;
        device.fail=base+4;
        cpu.PC=pc;
        cpu.SR=0x2710;
        cpu.A[0].u32=base+4;
        cpu.A[1].u32=base+8;
        put_word(pc,sub ? 0x9388 : 0xd388);
        descriptor_write(NULL,base,3);
        descriptor_write(NULL,base+4,10);
        step();
        assert(cpu.PC==handler+4 && e->depth==1);
        assert(cpu.A[0].u32==base+4 && cpu.A[1].u32==base+8);
        device.fail=0;
        step();
        step();
        assert(cpu.PC==pc+2 && !e->depth && be(ram+base+4)==(sub ? 6 : 14));
        assert(cpu.A[0].u32==base && cpu.A[1].u32==base+4);
        for(unsigned i=0;i<8;i++) {
            assert(device.reads[i]==1 && device.writes[i]==(i>=4));
        }
    }
    e->mmu.transfer=transfer;
    printf("%u-byte pages: destructive reads and repeated operand faults passed\n",p);
}
