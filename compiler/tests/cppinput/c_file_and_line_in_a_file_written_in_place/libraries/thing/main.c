/* __FILE__ and __LINE__ in a file written in place where it is included (in-place-includes.txt) are that file's name
   and its own line, as C's preprocessor gives them, and the includer's after it are the includer's own lines again:
   OpenSSL's radix tests, whose quic_radix.c includes terp.c, printed `INFO: @ quic_radix.c:1101` for terp.c's line 853,
   and each line after an include of a file written in place was its lines further on. */
#include <stdio.h>
#include <string.h>

static int failed = 0;

static void check(const char *file, int line, const char *wantedFile, int wantedLine)
{
    const char *name = strrchr(file, '/') ? strrchr(file, '/') + 1 : file;
    if (strcmp(name, wantedFile) != 0 || line != wantedLine)
    {
        printf("%s:%d where %s:%d was expected\n", name, line, wantedFile, wantedLine);
        failed = 1;
    }
}
#define CHECK_HERE(wantedFile, wantedLine) check(__FILE__, __LINE__, wantedFile, wantedLine)

#include "part.c"

int main(void)
{
    part();
    CHECK_HERE("main.c", 26);
    check(__FILE__, __LINE__, "main.c", 27);
    return failed;
}
