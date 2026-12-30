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
