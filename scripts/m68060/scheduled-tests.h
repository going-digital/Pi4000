/* SPDX-License-Identifier: MPL-2.0 */
/* Both DMA channels are armed before the first instruction. Only the
 * scheduler may advance the chipset during the run. */
struct dma_sample {
    uint32_t pc, sr, sp, data[5], code[4], ticks, interrupts, beam, countdown, stacked_pc;
};

static void scheduled_tests(unsigned p)
{
    static const uint8_t blank[901120];
    const unsigned pc=p+0x10c, pa=5*p+0x10c, sp=4*p-64, list=0x140000;
    unsigned linked=links, saved_mode=mode_blocks;
    struct dma_sample ref[512];
    /* RetroBench32 reads A and B as a single descending counter. */
    for (unsigned mode=0;mode<4;mode++) {
        cia[0][14]=1;
        cia[0][15]=1|(mode<<5);
        timer[0][0]=2;
        timer[0][1]=7;
        tick();
        assert(timer[0][1]==(mode==0 ? 6 : 7));
        tick();
        assert(timer[0][1]==(mode==0 ? 5 : mode==1 ? 7 : 6));
    }
    cia[0][14]=cia[0][15]=icr[0]=timer[0][0]=timer[0][1]=0;
    /* Sweep one complete period of the host CIA and AGA clocks. */
    for(unsigned phase=0;phase<40;phase++) for(unsigned pass=0;pass<2;pass++) {
        aga_reset(aga);
        mode_blocks=pass ? 2 : 0;
        cycles=phase;
        clocks=irqs=idle=0;
        cpu=(struct M68KState){.PC=pc,.SR=SR_S,.PCR=M060_PCR_RESET,
            .URP=0x200,.SRP=0x200,.TCR=p==4096 ? 0x8000 : 0xc000};
        cpu.A[7].u32=cpu.ISP.u32=sp;
        descriptor_write(NULL,0x200,0x602);
        descriptor_write(NULL,0x600,0x802);
        descriptor_write(NULL,0x800,1);
        descriptor_write(NULL,0x804,5*p+1);
        descriptor_write(NULL,0x80c,3*p+1);
        m060_flush(&host_exec.mmu,true,true,0,false);
        descriptor_write(NULL,0x6c,pc+64);
        descriptor_write(NULL,0x64,pc+66);
        descriptor_write(NULL,0x68,pc+68);
        put_word(pa+68,0x4e73);
        /* Place a one-shot CIA-A expiry around each DMA interrupt.
         * A higher priority IRQ may preempt the previous handler. */
        timer[0][0]=phase<20 ? 12+phase%6 : 43+phase%6;
        cia[0][14]=9;
        icr[0]=0;
        imask[0]=1;
        put_word(pa+64,0x4e73);
        put_word(pa+66,0x4e73);
        for(unsigned i=0;i<4;i++) put_word(pa+2*i,0x7001+i*513);
        put_word(pa+8,0x283c); /* MOVE.L #$12345678,D4 */
        descriptor_write(NULL,pa+10,0x12345678);
        put_word(pa+14,0x60f0); /* BRA.S back to the four MOVEQs */
        unsigned pos=phase%4, dst=pa+2*pos;
        put_word(list+32,0x7080+512*pos+phase);
        unsigned copper[]={0x0041,0xfffe,0x0058,65,0xffff,0xfffe};
        for(unsigned i=0;i<6;i++) put_word(list+2*i,copper[i]);
        aga_custom_wput(aga,0x2e,2); /* COPCON permits BLTSIZE */
        aga_custom_wput(aga,0x40,0x09f0);
        aga_custom_wput(aga,0x44,0xffff);
        aga_custom_wput(aga,0x46,0xffff);
        aga_custom_wput(aga,0x50,list>>16);
        aga_custom_wput(aga,0x52,(uint16_t)(list+32));
        aga_custom_wput(aga,0x54,dst>>16);
        aga_custom_wput(aga,0x56,dst);
        assert(!aga_disk_insert(aga,0,blank,sizeof blank,1));
        aga_disk_cia_prb(aga,0xff);
        aga_disk_cia_prb(aga,0x77);
        aga_custom_wput(aga,0x20,(pa+12)>>16);
        aga_custom_wput(aga,0x22,pa+12);
        aga_custom_wput(aga,0x24,0x8001);
        aga_custom_wput(aga,0x24,0x8001);
        aga_custom_wput(aga,0x80,list>>16);
        aga_custom_wput(aga,0x82,(uint16_t)list);
        aga_custom_wput(aga,0x9a,0xc04a);
        aga_custom_wput(aga,0x96,0x82d0);
        aga_custom_wput(aga,0x88,0);
        unsigned seen=0;
        while(cycles-phase<(pass ? 400 : 405)) {
            unsigned before=irqs;
            step();
            if(irqs!=before) {
                unsigned mask=cpu.PC==pc+64 ? 64 : cpu.PC==pc+68 ? 8 : 2;
                assert(cpu.PC==(mask==64 ? pc+64 : mask==8 ? pc+68 : pc+66));
                if(mask==8) {
                    assert(icr[0]&1);
                    icr[0]=0;
                }
                assert(!(seen&mask) && cpu.A[7].u32<sp && cpu.A[7].u32>=sp-24);
                unsigned offset=mask==64 ? 0x6c : mask==8 ? 0x68 : 0x64;
                assert((be(ram+cpu.A[7].u32+4)&65535)==offset);
                seen|=mask;
                /* Acknowledge the delivered interrupt before guest RTE. */
                aga_custom_wput(aga,0x9c,mask);
            }
            struct dma_sample sample={.pc=cpu.PC,.sr=cpu.SR,.sp=cpu.A[7].u32,
                .ticks=clocks,.interrupts=seen,.beam=aga_beam_word(aga),
                .countdown=timer[0][0],.stacked_pc=cpu.A[7].u32==sp ? 0 : be(ram+cpu.A[7].u32+2)};
            for(unsigned i=0;i<5;i++) sample.data[i]=cpu.D[i].u32;
            for(unsigned i=0;i<4;i++) sample.code[i]=be(ram+pa+4*i);
            if(pass) assert(!__builtin_memcmp(&sample,&ref[cycles-phase],sizeof sample));
            else ref[cycles-phase]=sample;
        }
        if(seen!=74) fprintf(stderr,"phase %u interrupts %u blits %u D4 %x\n",
                             phase,seen,aga_blit_count(aga),cpu.D[4].u32);
        assert(seen==74 && irqs==3 && cpu.A[7].u32==sp);
        assert(cpu.D[pos].u32==(uint32_t)(int8_t)(128+phase));
        assert(cpu.D[4].u32==0x1234aaaa);
        aga_disk_eject(aga,0);
    }
    assert(links>linked);
    cia[0][14]=imask[0]=icr[0]=timer[0][0]=0;
    mode_blocks=saved_mode;
    aga_reset(aga);
    printf("%u-byte pages: 40 scheduled CIA, Copper, blitter and DF0 phases passed\n",p);
}
