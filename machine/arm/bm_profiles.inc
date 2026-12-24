/* SPDX-License-Identifier: MIT
 * Included by bm_cfg.c. Only explicit menu actions change the boot CPU.
 * A .uae file cannot supply a kernel path or trigger a boot loop. */
enum { CPU_040, CPU_060, CPU_HYBRID, CPU_COUNT };
#if defined(CM5_060_HYBRID)
#define RUN_CPU CPU_HYBRID
#define CPU_TAG "hyb"
#elif defined(CM5_68060)
#define RUN_CPU CPU_060
#define CPU_TAG "060"
#else
#define RUN_CPU CPU_040
#define CPU_TAG "040"
#endif
static int requested_cpu = RUN_CPU;
static const char *const cpu_keys[] = {"68040", "68060", "hybrid"};
static const char *const cpu_labels[] = {"68040 JIT", "68060 JIT", "68060 Hybrid"};

const char *bm_osd_cpu_name(void) { return cpu_labels[requested_cpu]; }
int bm_osd_cpu_changed(void) { return requested_cpu != RUN_CPU; }
void bm_osd_cpu_step(int dir)
{
#ifdef BCM2712
    requested_cpu = (requested_cpu + CPU_COUNT + dir) % CPU_COUNT;
#else
    (void)dir;
#endif
}

static int profile_cpu(const char *text)
{
    char val[24];
    kv_get(text, "bm_cpu", val, sizeof val);
    if (!*val) return RUN_CPU;
    for (int i = 0; i < CPU_COUNT; i++) if (ieq(val, cpu_keys[i])) return i;
    return -1;
}

static int profile_name(const char *name, int n)
{
    if (n < 1 || n > 16) return 0;
    for (int i = 0; i < n; i++) {
        char c = name[i];
        if (!(c >= 'a' && c <= 'z') && !(c >= 'A' && c <= 'Z') &&
            !(c >= '0' && c <= '9') && c != '-' && c != '_') return 0;
    }
    return 1;
}

/* Only the offline installer creates this fixed-size selector. Never edit
 * config.txt, recovery or trial images from the profile switcher. */
static int cpu_select(int cpu, int commit)
{
    if (cpu < 0 || cpu >= CPU_COUNT) return -8;
    if (cpu == RUN_CPU) return 0;
#if defined(BCM2712) && !defined(CM5_STORAGE_RO) && !defined(CM5_JOBS) && !defined(PI4000_LAB)
    static const char lines[][19] = {
        "kernel=cpu040.img\n", "kernel=cpu060.img\n", "kernel=cpuhyb.img\n"
    };
    const int len = sizeof lines[0] - 1;
    bm_file_t selector, image, config;
    char buf[19], file[11];
    uint8_t tail[12];
    int rc = -8;
    char *t = NULL;
    if (bm_fat_mount(1)) goto done;
    if (bm_fat_find("config.txt", &config) || config.is_dir || config.size > 12000) goto done;
    t = bm_alloc(config.size + 1);
    if (!t || bm_fat_read(&config,t,config.size) != (int)config.size ||
        !strstr(t, "[cm5]\ninclude cpu.txt\n[all]")) goto done;
    /* Reject an inert commented directive or an overriding kernel below it. */
    const char *section = strstr(t,"[cm5]\ninclude cpu.txt\n[all]");
    if ((section != t && section[-1] != '\n') || strstr(section,"kernel=")) goto done;
    if (bm_fat_find("cpu.txt", &selector) || selector.is_dir || (selector.attr & 1) ||
        selector.size != (unsigned)len || bm_fat_read(&selector,buf,len) != len ||
        memcmp(buf,lines[RUN_CPU],len)) goto done;
    memcpy(file, lines[cpu]+7, 10);
    file[10] = 0;
    if (bm_fat_find(file,&image) || image.is_dir || image.size < 65536 ||
        image.size > 64u*1024*1024 || bm_fat_read_at(&image,image.size-12,tail,12) != 12 ||
        memcmp(tail,"P4CPU",5) || memcmp(tail+5,file+3,3) ||
        ((uint32_t)tail[8] | (uint32_t)tail[9]<<8 |
         (uint32_t)tail[10]<<16 | (uint32_t)tail[11]<<24) != image.size)
        goto done;
    rc = 0;
    if (commit) {
        rc = -9;
        if (!bm_fat_write_at(&selector,0,lines[cpu],len)) {
            bm_fat_invalidate();
            if (bm_fat_read(&selector,buf,len) == len && !memcmp(buf,lines[cpu],len))
                rc = 0;
        }
        if (rc) bm_fat_write_at(&selector,0,lines[RUN_CPU],len);
    }
done:
    if (t) bm_free(t);
    if (bm_fat_mount(2)) return -10;
    return rc;
#else
    (void)commit;
    return -8;
#endif
}
