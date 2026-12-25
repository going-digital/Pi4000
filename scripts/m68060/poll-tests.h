/* SPDX-License-Identifier: MPL-2.0 */
static unsigned poll_tests(void)
{
    enum { pc=0x1c000, data=0x2400 };
    unsigned cases=0;
    /* Dynamic absolute input, reused and modified immediate, all An.
     * Compare generated code with separate checked single steps. */
    for(unsigned a=0;a<8;a++) for(unsigned sub=0;sub<2;sub++) {
        unsigned ins[]={ (sub ? 0x91f9 : 0xd1f9)|(a<<9),0,data,
                         0xb584,0xc4bc,0x3333,0x3333,0xcebc,0xf0f0,0xf0f0 };
        for(unsigned k=0;k<10;k++) put_word(pc+k*2,ins[k]);
        prime_mixed(pc);
        for(unsigned j=0;j<2;j++) {
            cpu=(struct M68KState){.PC=pc,.PCR=M060_PCR_RESET,.SR=0x271f};
            cpu.D[2].u32=0x55555555; cpu.D[7].u32=0x87654321;
            cpu.A[a].u32=0xf0000000;
            cpu.ISP.u32=cpu.A[7].u32;
            store_data(ram+data,4,0x7fff1111+j);
            struct M68KState start=cpu;
            assert(fused_run(pc,ram+pc,4)==4);
            struct M68KState actual=cpu;
            cpu=start;
            for(unsigned k=0;k<4;k++) { cycles=0; step(); }
            assert(cpu.PC==actual.PC && cpu.SR==actual.SR &&
                   !__builtin_memcmp(cpu.D,actual.D,sizeof cpu.D) &&
                   !__builtin_memcmp(cpu.A,actual.A,sizeof cpu.A));
            cases++;
        }
        put_word(pc+12,0xaaaa);
        assert(!fused_run(pc,ram+pc,4));
        put_word(pc+2,0xdf); put_word(pc+4,0xf006);
        prime_mixed(pc);
        struct M68KState before=cpu;
        assert(!fused_run(pc,ram+pc,4) && !__builtin_memcmp(&cpu,&before,sizeof cpu));
        cases+=2;
    }
    /* VHPOSR is constant between device events. Check both branch
     * directions, signed overflow, X preservation and odd budgets. */
    put_word(pc,0x0c39);
    put_word(pc+4,0xdf); put_word(pc+6,0xf006);
    unsigned beam=aga_read(aga,0xdff006,1);
    for(unsigned n=1;n<=17;n++) for(unsigned k=0;k<4;k++) {
        put_word(pc+2,k&1 ? beam^128 : beam);
        put_word(pc+8,k&2 ? 0x67f6 : 0x66f6);
        cpu=(struct M68KState){.PC=pc,.PCR=M060_PCR_RESET,.SR=0x271f};
        struct M68KState start=cpu;
        unsigned used=absolute_op(0x0c39,ram+pc,n);
        assert(used==((k==1 || k==2) ? n : 1));
        struct M68KState actual=cpu;
        cpu=start;
        for(unsigned j=0;j<used;j++) { cycles=0; step(); }
        assert(cpu.PC==actual.PC && cpu.SR==actual.SR);
        cases++;
    }
    cpu=(struct M68KState){.PC=pc,.PCR=M060_PCR_RESET,.SR=0x2700};
    put_word(pc+2,0xdf); put_word(pc+4,0xf09a);
    assert(!absolute_op(0x4279,ram+pc,1));
    cpu.PC=pc+4094;
    assert(!absolute_op(0x0c39,ram+pc+4094,1));
    cpu=(struct M68KState){.PCR=M060_PCR_RESET,.SR=0x2700};
    return cases+2;
}
