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

static int boot(const char *name, const char *expected, const char *frames, const char *disk)
{
    printf("BEGIN %s\n",name);
    pid_t child=fork();
    if(child==0) {
        setenv("M68060_CAPTURE","1",1);
        if(access("/hybrid",F_OK)==0) setenv("M68060_CPU_RATE","1",1);
        execl("/host","host","rom","/kick.rom","/screen.ppm",frames,disk,(char *)NULL);
        perror("exec boot");
        _exit(127);
    }
    int status;
    if(child<0 || waitpid(child,&status,0)!=child || status) return 1;
    FILE *a=fopen("/screen.ppm","rb"), *b=fopen(expected,"rb");
    if(!a || !b) return 1;
    int c;
    do {
        c=fgetc(a);
        if(c!=fgetc(b)) { puts("Frame mismatch"); return 1; }
    } while(c!=EOF);
    if(ferror(a) || ferror(b)) return 1;
    fclose(a);
    fclose(b);
    unlink("/screen.ppm");
    printf("END %s pixel match\n",name);
    return 0;
}

int main(void)
{
    if(getpid()!=1) return 2;
    setbuf(stdout,NULL);
    printf("SM06 Linux page size %ld\n",sysconf(_SC_PAGESIZE));
    int failed=run("model",NULL,NULL);
    /* The strict fixtures require page faults and unimplemented FSIN. */
    if(access("/hybrid",F_OK)!=0) {
        failed|=run("ref","/ref.bin",NULL);
        failed|=run("fault","/fault.bin",NULL);
        failed|=run("blocks",NULL,"direct");
        failed|=run("blocks",NULL,"dispatch");
        failed|=run("blocks",NULL,"chain");
    } else failed|=run("resident-test",NULL,NULL);
    failed|=run("io-test",NULL,NULL);
    if(access("/kick.rom",F_OK)==0) {
        failed|=boot("Kickstart","/kick.ppm","310",NULL);
        failed|=boot("Workbench","/wb.ppm","1100","/wb.adf");
    }
    puts(failed ? "SM06 FAILED" : "SM06 PASS");
    reboot(RB_POWER_OFF);
    for(;;) pause();
}
