// SPDX-License-Identifier: MPL-2.0
// No shell, device opens, module loader, block mounts or stock startup scripts.
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <unistd.h>

static int inventory(const char *path, const char *prefix)
{
    DIR *dir = opendir(path);
    if (!dir) return errno == ENOENT && !strcmp(path, "/sys/class/mtd") ? 0 : -1;
    int found = 0;
    struct dirent *entry;
    for (;;) {
        errno = 0;
        entry = readdir(dir);
        if (!entry) {
            if (errno) found = -1;
            break;
        }
        if (!strncmp(entry->d_name, prefix, strlen(prefix))) {
            printf("Unexpected %s/%s\n", path, entry->d_name);
            found++;
        }
    }
    closedir(dir);
    return found;
}

int main(void)
{
    if (getpid() != 1) return 1;
    setbuf(stdout, NULL);
    puts("SM15 RAM init started");
    int ok = !mount("sysfs", "/sys", "sysfs", MS_RDONLY|MS_NOSUID|MS_NOEXEC|MS_NODEV, NULL)
          && inventory("/sys/module", "nand") == 0
          && inventory("/sys/class/block", "nand") == 0
          && inventory("/sys/class/mtd", "mtd") == 0
          && inventory("/sys/class/block", "mtd") == 0;
    puts(ok ? "SM15 RAM inventory complete" : "SM15 STOP unexpected storage or missing sysfs");
#ifdef VM_TEST
    reboot(RB_POWER_OFF);
#endif
    for (;;) pause();
}
