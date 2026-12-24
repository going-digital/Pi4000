/* SPDX-License-Identifier: MPL-2.0
 * PID 1 only for the disposable SM06 regression initramfs. */
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/reboot.h>
#include <sys/wait.h>

static int run(const char *mode, const char *file, const char *link)
{
    printf("BEGIN %s\n",link ? link : mode);
    pid_t child=fork();
    if(child==0) {
        if(link) setenv("M68060_LINK",link,1);
        execl("/host","host",mode,file,(char *)NULL);
        perror("exec host");
        _exit(127);
    }
    int status;
    if(child<0 || waitpid(child,&status,0)!=child) return 1;
    printf("END %s status=%d\n",link ? link : mode,status);
    return status!=0;
}

int main(void)
{
    if(getpid()!=1) return 2;
    setbuf(stdout,NULL);
    printf("SM06 Linux page size %ld\n",sysconf(_SC_PAGESIZE));
    int failed=run("ref","/ref.bin",NULL);
    failed|=run("fault","/fault.bin",NULL);
    failed|=run("blocks",NULL,"direct");
    failed|=run("blocks",NULL,"dispatch");
    failed|=run("blocks",NULL,"chain");
    puts(failed ? "SM06 FAILED" : "SM06 PASS");
    reboot(RB_POWER_OFF);
    for(;;) pause();
}
