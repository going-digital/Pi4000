// SPDX-License-Identifier: MIT
// Exclusive to CM5 benchmark trials. Writes reach only the RAM sector cache.
#define LABROOT "amiga/hdd/BenchBoot"
static int stage_file(const char *folder,const char *name,const void *data,uint32_t size)
{
    bm_file_t f;
    const char *dir = folder[0]=='S' ? LABROOT "/S" : LABROOT "/P4Lab";
#ifdef CM5_CPU_TRIAL
    if (folder[0]=='L') dir=LABROOT "/Libs";
#endif
    char path[96];
    strcpy(path,dir);
    strcat(path,"/");
    strcat(path,name);
    if (bm_fat_find(path,&f) && bm_fat_create(dir,name,0,&f)) return -1;
    return bm_fat_rewrite(&f,data,size);
}
#if defined(CM5_CPU_TRIAL) && !defined(CM5_HYBRID_CORPUS)
#include "bm_crypto.h"
/* ADoom resolves demo3 inside the IWAD. End the recording early only
   in the private RAM overlay after checking the entire original lump. */
static int stage_quick(unsigned start, unsigned ticks, const uint8_t *expected)
{
    static uint8_t demo[13+4*2134+1];
    bm_file_t f;
    bm_sha256_t ctx;
    uint8_t digest[32], end=0x80;
    if (ticks>=2134 || bm_fat_find(LABROOT "/Bench/doom/doom1.wad",&f) ||
        bm_fat_read_at(&f,start,demo,sizeof demo)!=sizeof demo) return -1;
    bm_sha256_init(&ctx);
    bm_sha256_update(&ctx,demo,sizeof demo);
    bm_sha256_final(&ctx,digest);
    if (memcmp(digest,expected,32)) return -1;
    return bm_fat_write_at(&f,start+13+ticks*4,&end,1);
}
#endif
static int stage_jobs(void)
{
    bm_file_t f;
    if (bm_fat_find(LABROOT "/S/Startup-Sequence",&f)) return -10;
    if (bm_fat_find(LABROOT "/P4Lab",&f) && bm_fat_create(LABROOT,"P4Lab",1,&f)) return -11;
#include "cm5_jobs_generated.h"
    return 0;
}
