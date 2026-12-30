/* SPDX-License-Identifier: MPL-2.0
 * Mixed register traces representative of a quadratic escape test.
 * Replay the generated code until its first exit, then run the same
 * bounded fallback as the kernel. Excludes integer loop and display. */
static void hybrid_profile(bool verify)
{
    extern block squares,update;
    unsigned exits[128]={0}, trips=0, translated=0, software=0;
    clock_t start=clock();
    for (unsigned sample=0;sample<1024;sample++) {
        strict_reset();
        cpu.FPActive=1;
        cpu.FPFrame=0x6000;
        cpu.FP[3].d=(float)((int)(sample%32)-22)/16.0f;
        cpu.FP[4].d=(float)((int)(sample/32)-16)/16.0f;
        for (unsigned iter=0;iter<48;iter++) {
            ++trips;
            for (unsigned part=0;part<2;part++) {
                unsigned n=6+part;
                struct M68KState saved;
                if (verify) saved=cpu;
                struct result r={.start_pc=0x4000,.fpsr=cpu.FPSR};
                __builtin_memcpy(&r.fp0,cpu.FP,16);
                __builtin_memcpy(r.fp2_7,cpu.FP+2,48);
                cpu.DispatchRequest=0;
                execute(&cpu,part ? update : squares,&r);
                __builtin_memcpy(cpu.FP,&r.fp0,16);
                __builtin_memcpy(cpu.FP+2,r.fp2_7,48);
                cpu.FPSR=r.fpsr;
                if (verify) cpu.FPIAR=r.fpiar;
                cpu.PC=r.pc;
                unsigned at=(r.pc-0x4000)/4;
                assert(at<=n && !!cpu.DispatchRequest==(at<n));
                translated+=at;
                if (at<n) {
                    exits[mixed_ops[part][at]&127]++;
                    uint8_t code[28];
                    for(unsigned j=at;j<n;j++) {
                        code[j*4]=0xf2; code[j*4+1]=0;
                        code[j*4+2]=mixed_ops[part][j]>>8;
                        code[j*4+3]=mixed_ops[part][j];
                    }
                    unsigned count=m060_fp_run(&cpu,code+4*at,4*(n-at));
                    assert(count==n-at);
                    software+=count;
                }
                if (verify) {
                    struct M68KState mixed=cpu;
                    cpu=saved;
                    cpu.PC=0x4000;
                    for(unsigned j=0;j<n;j++) fp_step(0xf200,mixed_ops[part][j]);
                    assert(cpu.PC==mixed.PC && cpu.FPSR==mixed.FPSR &&
                           cpu.FPIAR==mixed.FPIAR && cpu.FPValid==mixed.FPValid);
                    for (unsigned j=0;j<8;j++) {
                        assert(cpu.FP[j].u64==mixed.FP[j].u64);
                        if (cpu.FPValid&(1u<<j))
                            assert(cpu.FPSig[j]==mixed.FPSig[j] && cpu.FPExp[j]==mixed.FPExp[j]);
                    }
                    cpu=mixed;
                }
                if (!part && cpu.FP[7].d>4) goto escaped;
            }
        }
escaped: ;
    }
    if (verify) {
        printf("Hybrid mixed: %u operations matched single stepping\n",translated+software);
        return;
    }
    printf("Hybrid mixed: %u iterations, %u translated, %u software, exits MOVE=%u SGLMUL=%u ADD=%u SUB=%u, %.1f ns/iteration (Mac harness)\n",
           trips,translated,software,exits[0],exits[39],exits[34],exits[40],
           1e9*(clock()-start)/CLOCKS_PER_SEC/trips);
}
