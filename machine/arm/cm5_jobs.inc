// SPDX-License-Identifier: MIT
// Exclusive to CM5 benchmark trials. Writes reach only the RAM sector cache.
#define LABROOT "amiga/hdd/BenchBoot"
static int stage_file(const char *folder,const char *name,const void *data,uint32_t size)
{
    bm_file_t f;
    const char *dir = folder[0]=='S' ? LABROOT "/S" : LABROOT "/P4Lab";
    char path[96];
    strcpy(path,dir);
    strcat(path,"/");
    strcat(path,name);
    if (bm_fat_find(path,&f) && bm_fat_create(dir,name,0,&f)) return -1;
    return bm_fat_rewrite(&f,data,size);
}
static int stage_jobs(void)
{
    bm_file_t f;
    if (bm_fat_find(LABROOT "/S/Startup-Sequence",&f)) return -10;
    if (bm_fat_find(LABROOT "/P4Lab",&f) && bm_fat_create(LABROOT,"P4Lab",1,&f)) return -11;
#include "cm5_jobs_generated.h"
    return 0;
}
