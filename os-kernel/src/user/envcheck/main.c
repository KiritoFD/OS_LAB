#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main(void)
{
    const char *value = getenv("TEST_ENV");
    if (value == NULL || strcmp(value, "FROM_INIT") != 0) {
        puts("envcheck: FAIL");
        return 1;
    }
    errno = 0;
    if (syscall(0x1ffffUL) != -1 || errno != ENOSYS) {
        puts("envcheck: unknown syscall errno FAIL");
        return 1;
    }
    puts("envcheck: unknown syscall ENOSYS verified");
    puts("envcheck: PASS");
    return 0;
}
