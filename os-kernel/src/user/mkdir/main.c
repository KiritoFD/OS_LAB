#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

int main(int argc, char *argv[])
{
    if (argc < 2) {
        const char usage[] = "usage: mkdir dir...\n";
        write(2, usage, sizeof(usage) - 1);
        return 1;
    }
    int status = 0;
    for (int i = 1; i < argc; i++) {
        if (mkdir(argv[i], 0777) < 0) {
            const char msg[] = "mkdir: cannot create ";
            write(2, msg, sizeof(msg) - 1);
            write(2, argv[i], strlen(argv[i]));
            write(2, "\n", 1);
            status = 1;
        }
    }
    return status;
}
