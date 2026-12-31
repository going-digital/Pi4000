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

/* A deep zoom can retain low bits in either offset. Keep that state in
 * the software engine instead of rounding it for the block harness. */
static unsigned extended_pixel(void)
{
    static const uint8_t square[]={
        0xf2,0,0,0x80, 0xf2,0,0,0xa7, 0xf2,0,0x19,0, 0xf2,0,0x19,0x27,
        0xf2,0,7,0x80, 0xf2,0,0xb,0xa2};
    static const uint8_t compare[]={0xf2,0x3c,0x47,0xb8,0x40,0x80,0,0};
    static const uint8_t update[]={
        0xf2,0,0x18,0x27, 0xf2,0,0,0x22, 0xf2,0,3,0, 0xf2,0,0x13,0x22,
        0xf2,0,0xc,0xa2, 0xf2,0,4,0, 0xf2,0,8,0x28};
    for (unsigned i=0;i<48;i++) {
        cpu.PC=0x4000;
        assert(m060_fp_run(&cpu,square,sizeof square)==6);
        assert(m060_fp_run(&cpu,compare,sizeof compare)==1);
        if (!(cpu.FPSR & (X_N|X_Z))) return i;
        assert(m060_fp_run(&cpu,update,sizeof update)==7);
    }
    return 48;
}

#ifdef CM5_FP64_OFFSETS
/* Below the binary32 normal range the old path used the software
 * engine. Compare the coordinates themselves, even when every pixel
 * has the same iteration count. Keep this outside the timed replay. */
static void tiny_coordinates(void)
{
    extern block pixel_x,pixel_y;
    for (unsigned depth=1145;depth<=1595;depth+=5) {
        union { double d; uint64_t bits; } scale={.d=pixel_scale(depth)};
        for (unsigned row=0;row<2;row++) {
            int limit=row ? 100 : 160;
            for (int i=-limit;i<limit;i++) {
                union { double d; uint64_t bits; } coord={.d=i};
                struct m060_result_fp mul=m060_calculate(0x27,0,
                    m060_unpack(scale.bits,64),m060_unpack(coord.bits,64));
                struct m060_result_fp offset=m060_calculate(row ? 0x22 : 0x28,
                    0,mul.value,m060_unpack(row ? 0x3e06f694 : 0x3f3e5c92,32));
                assert(!mul.vector && !offset.vector && !(offset.value.sig&2047));
                uint64_t bits=m060_pack(offset.value,64);
                strict_reset();
                cpu.FPActive=1;
                struct result r={.start_pc=0x4000,.d0=i,.fp2_7={0,0,0,scale.d}};
                execute(&cpu,row ? pixel_y : pixel_x,&r);
                assert(!cpu.DispatchRequest && !cpu.FPValid &&
                       !__builtin_memcmp(&bits,&r.fp2_7[1+row],8));
            }
        }
    }
    puts("Deep FP offsets: 47320 coordinates matched software");
}
#endif

static void pixel_profile(void)
{
    extern block orbit_base,orbit;
    extern block pixel_x,pixel_y;
    static const uint8_t row[]={0xf2,2,0x42,0x27,0xf2,0x3c,0x46,0x22,0x3e,6,0xf6,0x94};
    static const uint8_t col[]={0xf2,0,0x41,0xa7,0xf2,0x3c,0x45,0xa8,0x3f,0x3e,0x5c,0x92,
                                0xf2,6,0x47,0,0xf2,6,0x44,0};
    /* RetroBench32 advances five steps per displayed frame. */
    const char *sweep=getenv("CM5_LIVE_SWEEP");
    unsigned last=sweep ? 300 : 20;
#ifdef CM5_FP64_OFFSETS
    tiny_coordinates();
    if (sweep) last=1595; /* All 320 live profile slots, including tiny scales. */
#endif
    for (unsigned depth=0;depth<=last;depth+=sweep ? 5 : 20) {
        double scale=pixel_scale(depth);
        unsigned first=0;
#ifdef CM5_FP64_OFFSETS
        if (sweep) first=2;
#endif
        unsigned reference[3]={0};
        for (unsigned mode=first;mode<(sweep ? first+2 : 4);mode++) {
            unsigned joined=mode&1;
            strict_reset();
            cpu.FPActive=1;
            unsigned updates=0,escapes=0,hash=0,wide=0;
            clock_t t=clock();
            for (int y=-100;y<100;y++) {
                cpu.PC=0x4000;
                cpu.D[2].u32=y;
                cpu.FPValid=0;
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
                    cpu.FPValid&=1u<<4;
                    cpu.FP[3].d=scale;
                    if (mode<2) assert(m060_fp_run(&cpu,col,sizeof col)==4);
                    else {
                        struct result xr={.start_pc=0x4000,.d0=x,.fp2_7={0,0,0,scale}};
                        execute(&cpu,pixel_x,&xr);
                        assert(!cpu.DispatchRequest && xr.pc==0x4018 && !xr.fp0 && !xr.fp2_7[4]);
                        cpu.FP[3].d=xr.fp2_7[1];
                    }
                    struct result r={.start_pc=0x4000,.fp2_7={0,cpu.FP[3].d,cpu.FP[4].d}};
                    if (cpu.FPValid) {
                        assert(sweep);
                        ++wide;
                        r.d0=extended_pixel();
                    } else execute(&cpu,joined ? orbit : orbit_base,&r);
                    assert(!cpu.DispatchRequest && r.d0<=48);
                    updates+=r.d0;
                    escapes+=r.d0<48;
                    hash=((hash<<5)|(hash>>27))^r.d0;
                }
            }
            if (sweep) {
                if (!joined) {
                    reference[0]=updates;
                    reference[1]=escapes;
                    reference[2]=hash;
                } else assert(updates==reference[0] && escapes==reference[1] && hash==reference[2]);
                if (depth>=120) assert(updates==3072000 && !escapes && !hash);
                if (depth==285) assert(wide==(first ? 0 : 31072));
                printf("Live zoom=%u joined=%u scale=%.17g wide=%u updates=%u escapes=%u hash=%08x ns/test=%.3f\n",
                       depth,joined,scale,wide,updates,escapes,hash,
                       1e9*(clock()-t)/CLOCKS_PER_SEC/(updates+escapes));
                continue;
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
