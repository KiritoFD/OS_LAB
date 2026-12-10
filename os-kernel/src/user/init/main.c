#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/sysmacros.h>

#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

char *argv[] = { "sh", 0 };
char *envcheck_argv[] = { "envcheck", 0 };
char *envp[] = { "TEST_ENV=FROM_INIT", 0 };

int main()
{
    int pid, wpid;

    if (open("console", O_RDWR) < 0) {
        /* Character device, major 1 = console. */
        mknod("console", S_IFCHR, makedev(1, 0));
        open("console", O_RDWR);
    }
    dup(0); // stdout
    dup(0); // stderr

    /* Run a separate process so getenv() observes the stack constructed by
     * execve, rather than init's initial kernel-provided stack. */
    pid = fork();
    if (pid < 0) {
        printf("init: environment test fork failed\n");
        exit(1);
    }
    if (pid == 0) {
        execve("envcheck", envcheck_argv, envp);
        printf("init: exec envcheck failed\n");
        exit(1);
    }
    int status;
    if (wait(&status) != pid || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        printf("init: environment verification failed\n");
        exit(1);
    }
    printf("init: environment verified\n");

    while (1) {
        printf("init: starting sh\n");
        pid = fork();
        if (pid < 0) {
            printf("init: fork failed\n");
            exit(1);
        }
        if (pid == 0) {
            execve("sh", argv, envp);
            printf("init: exec sh failed\n");
            exit(1);
        }
        while ((wpid = wait(NULL)) >= 0 && wpid != pid)
            printf("zombie!\n");
    }

    return 0;
}
