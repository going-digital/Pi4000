/* SPDX-License-Identifier: MIT
 * Run the actual menu persistence code against two in-memory FAT volumes. */
#include <assert.h>
#include <setjmp.h>
#include "bm_cfg.c"

static jmp_buf reboot;
static int volume = 2, fail_selector;
static char selector[19], target[11], tail[12];
static char saved[CFG_CAP], ini_disk[4096], original[CFG_CAP];
static const char config[] = "pi4000_hdmi=1080p\nhdmi_group=1\nhdmi_mode=31\n[cm5]\ninclude cpu.txt\n[all]\n";

void bm_pi_reboot(void) { longjmp(reboot,1); }
void bm_fat_invalidate(void) {}
int bm_fat_mount(int n) { volume=n; return 0; }
int aga_disk_writeback_take(int d,int idle,uint8_t *data,uint32_t cap,uint32_t *size,uint8_t *bits)
{
    (void)d;(void)idle;(void)data;(void)cap;(void)size;(void)bits;
    return 0;
}
int aga_disk_drive_present(int n) { return n == 3; }
int get_edid_block(uint32_t i, uint8_t *p) { (void)i;(void)p;return -1; }
int bm_fat_find(const char *path, bm_file_t *f)
{
    memset(f,0,sizeof *f);
    strcpy(f->name,path);
    if (volume == 1) {
        if (!strcmp(path,"cpu.txt")) f->size = strlen(selector);
        else if (!strcmp(path,"config.txt")) f->size = strlen(config);
        else if (!strcmp(path,target)) f->size = 65536;
        else return -1;
    } else {
        if (!strcmp(path,"amiga/dat/bm-amiga.ini")) f->size = strlen(ini_disk);
        else if (!strcmp(path,"amiga/config/A4000.uae")) f->size = strlen(original);
        else return -1;
    }
    return 0;
}
int bm_fat_create(const char *dir,const char *name,int is_dir,bm_file_t *f)
{
    assert(volume == 2 && !strcmp(dir,"amiga/config") && !is_dir);
    memset(f,0,sizeof *f);
    strcpy(f->name,name);
    return 0;
}
int bm_fat_delete(const char *path) { (void)path; return 0; }
int bm_fat_rewrite(bm_file_t *f,const void *data,uint32_t len)
{
    if (volume == 1) { assert(!strcmp(f->name,"config.txt")); return 0; }
    assert(volume == 2);
    char *out = !strcmp(f->name,"amiga/dat/bm-amiga.ini") ? ini_disk :
                !strcmp(f->name,"amiga/config/A4000.uae") ? original : saved;
    memcpy(out,data,len); out[len] = 0;
    return 0;
}
int bm_fat_read(const bm_file_t *f,void *dst,uint32_t n)
{
    const char *s = !strcmp(f->name,"config.txt") ? config :
                    !strcmp(f->name,"cpu.txt") ? selector :
                    !strcmp(f->name,"amiga/config/A4000.uae") ? original : saved;
    assert(strlen(s) == n);
    memcpy(dst,s,n);
    return n;
}
int bm_fat_read_at(const bm_file_t *f,uint64_t off,void *dst,uint32_t n)
{
    assert(volume == 1 && off+n == f->size && n == 12);
    memcpy(dst,tail,n);
    return n;
}
int bm_fat_write_at(bm_file_t *f,uint64_t off,const void *buf,uint32_t n)
{
    assert(volume == 1 && !strcmp(f->name,"cpu.txt") && !off && n == 18);
    if (fail_selector) return -1;
    memcpy(selector,buf,n);
    return 0;
}

int main(void)
{
    const char base[] = "chipset=aga\nhardfile2=rw,DH0:Work.hdf,32,1,2,512\nkeep=unchanged\n";
    assert(!add_cfg("A4000.uae",base,strlen(base)));
    cur_cfg = sel_cfg = 0;
    sd_ok = ini_complete = 1;
    msys.kick = -2;
    msys.chip_kb = 2048;
    msys.z3_mb = 128;
    msys_boot = msys;
    strcpy(drv_path[3],"amiga/adf/games/test.adf");
    assert(!bm_osd_save_restart(NULL));
    assert(strstr(original,"floppy3=amiga/adf/games/test.adf"));
    assert(strstr(ini_disk,"profile=A4000.uae"));
    assert(bm_profile_copy("../escape",NULL) < 0);
    assert(bm_profile_copy("A4000",NULL) == -3);
    assert(bm_profile_copy("abcdefghijklmnopq",NULL) < 0);
    bm_osd_ecs_set(2);
    bm_osd_cpu_step(1);
    assert(bm_osd_cpu_changed() && bm_osd_needs_restart());
    assert(!bm_profile_copy("Demo-1",NULL));
    assert(bm_profile_copy("demo-1",NULL) == -3);
    assert(strstr(saved,"chipset=ocs") && strstr(saved,"keep=unchanged"));
    assert(strstr(saved,"DH0:Work.hdf") && strstr(saved,"floppy3=amiga/adf/games/test.adf"));
    assert(strstr(original,"chipset=aga"));
    kv_set(cfgs[0].text,&cfgs[0].len,CFG_CAP,"unsaved","1");
    strcpy(drv_path[3],"amiga/adf/other.adf");
    flp_remember(3);
    assert(strstr(original,"floppy3=amiga/adf/other.adf") && !strstr(original,"unsaved"));
    assert(profile_cpu(saved) == requested_cpu);
    assert(profile_cpu("bm_cpu=bogus") == -1);
    assert(profile_cpu("cpu_model=68060") == RUN_CPU);
    sys_from_text(&msys,saved);
    assert(bm_osd_ecs() == 2);
    sys_from_text(&msys,"chipset=ecs\n");
    assert(bm_osd_ecs() == 1);
    bm_osd_model_set(1);
    assert(bm_osd_ecs() == 1 && bm_osd_model_changed());
    bm_osd_model_cancel();
    assert(bm_osd_model() == 0);
    bm_osd_model_set(1);
    const char *tags[] = {"040","060","hyb"};
    snprintf(selector,sizeof selector,"kernel=cpu%s.img\n",tags[RUN_CPU]);
    assert(bm_osd_save_restart(NULL) == -8 && volume == 2);
    assert(strstr(ini_disk,"profile=A4000.uae"));
    snprintf(target,sizeof target,"cpu%s.img",tags[requested_cpu]);
    assert(bm_osd_save_restart(NULL) == -8 && volume == 2);
    memcpy(tail,"P4CPU",5); memcpy(tail+5,target+3,3); tail[10]=1;
#if !defined(PI4000_LAB)
    fail_selector = 1;
    assert(bm_osd_save_restart(NULL) == -9 && volume == 2);
    assert(strstr(ini_disk,"profile=A4000.uae"));
    fail_selector = 0;
    if (!setjmp(reboot)) { bm_osd_save_restart(NULL); assert(0); }
    assert(volume == 2 && strstr(selector,target) && strstr(ini_disk,"profile=Demo-1.uae"));
    strcpy(ini_text,ini_disk);
    assert(boot_profile() == 1);
    strcpy(ini_text,"profile=Removed.uae\n");
    assert(boot_profile() == 0);
    assert(strstr(saved,"chipset=ocs") && strstr(original,"chipset=aga"));
#else
    assert(bm_osd_save_restart(NULL) == -8 && volume == 2);
#endif
    bm_file_t disk = {.size = strlen(saved)};
    strcpy(disk.name,"Third.UAE");
    cfg_cb(&disk,NULL);
    assert(ncfg == 3 && !strcmp(bm_osd_model_name(2),"Third"));
    strcpy(disk.name,"bad/path.uae");
    cfg_cb(&disk,NULL);
    assert(ncfg == 3);
    puts("Profile, drive isolation and CPU selector checks passed: " CPU_TAG);
    return 0;
}

void test_menu_init(void)
{
    const char *text = def_text_for("A4000.uae","");
    cur_cfg = sel_cfg = add_cfg("A4000.uae",text,strlen(text));
    sys_from_text(&msys,text);
    msys_boot = msys;
    sd_ok = 1;
    msys.kick = -3; /* host preview uses the built-in ROM choice */
    flp = bm_alloc(FLP_MAX*sizeof *flp);
    strcpy(drv_path[3],"amiga/adf/G.adf");
}

int bm_fat_list(const char *dir,int (*cb)(const bm_file_t *,void *),void *ctx)
{
    int adf = !strcmp(dir,"amiga/adf");
    if (!adf && strcmp(dir,"amiga/hdf")) return 0;
    for (int i=0;i<15;i++) {
        bm_file_t file = {.size=901120};
        snprintf(file.name,sizeof file.name,"%c.%s",'A'+i,adf ? "adf" : "hdf");
        if (cb(&file,ctx)) return i+1;
    }
    return 15;
}
