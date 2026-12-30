/* SPDX-License-Identifier: MPL-2.0
 * Use the complete translated loop, including its integer counter.
 * Coordinates are exactly representable. Never time a partial orbit. */
static void fixed_orbit(void)
{
    extern block orbit_base,orbit;
    for (unsigned grid=0;grid<3;grid++) {
        double scale=grid==0 ? 1./64 : grid==1 ? 1./2048 : 0;
        static const unsigned expected[][3]={
            {89412,2591,0x3771b7b4},{155937,1795,0xa8bea3fd},{196608,0,0}};
        for (unsigned sample=0;sample<8;sample++) {
            unsigned joined=(sample^(sample>>1))&1;
            strict_reset();
            cpu.FPActive=1;
            unsigned updates=0,escaped=0,hash=0;
            clock_t t=clock();
            for (int y=-63;y<=63;y+=2) for (int x=-63;x<=63;x+=2) {
                struct result r={.start_pc=0x4000,.fp2_7={0,
                    scale ? x*scale-.75 : -.125, scale ? y*scale+.125 : .25}};
                execute(&cpu,joined ? orbit : orbit_base,&r);
                assert(!cpu.DispatchRequest && r.d0<=48);
                assert(r.pc==0x4000+(r.d0==48 ? 72 : 98));
                updates+=r.d0;
                escaped+=r.d0<48;
                hash=((hash<<5)|(hash>>27))^r.d0;
            }
            double elapsed=1e9*(clock()-t)/CLOCKS_PER_SEC;
            assert(updates==expected[grid][0] && escaped==expected[grid][1] &&
                   hash==expected[grid][2]);
            printf("Orbit grid=%u joined=%u updates=%u escapes=%u hash=%08x ns/test=%.3f\n",
                   grid,joined,updates,escaped,hash,elapsed/(updates+escaped));
        }
    }
}

#ifdef CM5_FP_MIXED_SOURCE
/* Source the row and column from the same software runs as the initial
 * Hybrid JIT. The independently emitted orbit includes both branches. */
static double pixel_scale(unsigned zoom)
{
    struct m060_real scale=m060_calculate(0x24,0,m060_unpack(0x404ccccd,32),
                                            m060_unpack(0x43a00000,32)).value;
    struct m060_real factor=m060_unpack(0x3f800000,32);
    for (unsigned i=0;i<zoom;i++)
        factor=m060_calculate(0x27,0,factor,m060_unpack(0x3f6e147b,32)).value;
    if (zoom) scale=m060_calculate(0x27,0,scale,factor).value;
    union { uint64_t bits; double value; } u={m060_pack(scale,64)};
    return u.value;
}

static void pixel_profile(void)
{
    extern block orbit_base,orbit;
    extern block pixel_x,pixel_y;
    static const uint8_t row[]={0xf2,2,0x42,0x27,0xf2,0x3c,0x46,0x22,0x3e,6,0xf6,0x94};
    static const uint8_t col[]={0xf2,0,0x41,0xa7,0xf2,0x3c,0x45,0xa8,0x3f,0x3e,0x5c,0x92,
                                0xf2,6,0x47,0,0xf2,6,0x44,0};
    for (unsigned depth=0;depth<=20;depth+=20) {
        double scale=pixel_scale(depth);
        for (unsigned mode=0;mode<4;mode++) {
            unsigned joined=mode&1;
            strict_reset();
            cpu.FPActive=1;
            unsigned updates=0,escapes=0,hash=0;
            clock_t t=clock();
            for (int y=-100;y<100;y++) {
                cpu.PC=0x4000;
                cpu.D[2].u32=y;
                cpu.FP[4].d=scale;
                if (mode<2) assert(m060_fp_run(&cpu,row,sizeof row)==2);
                else {
                    struct result yr={.start_pc=0x4000,.d0=y,.fp2_7={0,0,0,scale}};
                    execute(&cpu,pixel_y,&yr);
                    assert(!cpu.DispatchRequest && yr.pc==0x4010);
                    cpu.FP[4].d=yr.fp2_7[2];
                }
                for (int x=-160;x<160;x++) {
                    cpu.PC=0x4000;
                    cpu.D[0].u32=x;
                    cpu.FP[3].d=scale;
                    if (mode<2) assert(m060_fp_run(&cpu,col,sizeof col)==4 && !cpu.FPValid);
                    else {
                        struct result xr={.start_pc=0x4000,.d0=x,.fp2_7={0,0,0,scale}};
                        execute(&cpu,pixel_x,&xr);
                        assert(!cpu.DispatchRequest && xr.pc==0x4018 && !xr.fp0 && !xr.fp2_7[4]);
                        cpu.FP[3].d=xr.fp2_7[1];
                    }
                    struct result r={.start_pc=0x4000,.fp2_7={0,cpu.FP[3].d,cpu.FP[4].d}};
                    execute(&cpu,joined ? orbit : orbit_base,&r);
                    assert(!cpu.DispatchRequest && r.d0<=48);
                    updates+=r.d0;
                    escapes+=r.d0<48;
                    hash=((hash<<5)|(hash>>27))^r.d0;
                }
            }
            assert(updates==(depth ? 2739500 : 1003246) && escapes==(depth ? 10418 : 48053));
            assert(hash==(depth ? 0x79eaa72fu : 0x292108b4u));
            printf("Pixel zoom=%u joined=%u setup_jit=%u updates=%u escapes=%u hash=%08x ns/test=%.3f\n",
                   depth,joined,mode>>1,updates,escapes,hash,
                   1e9*(clock()-t)/CLOCKS_PER_SEC/(updates+escapes));
        }
    }
}
#endif
