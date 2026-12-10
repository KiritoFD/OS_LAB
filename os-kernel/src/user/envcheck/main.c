#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(void)
{
    const char *value = getenv("TEST_ENV");
    if (value == NULL || strcmp(value, "FROM_INIT") != 0) {
        puts("envcheck: FAIL");
        return 1;
    }
    puts("envcheck: PASS");
    return 0;
}
