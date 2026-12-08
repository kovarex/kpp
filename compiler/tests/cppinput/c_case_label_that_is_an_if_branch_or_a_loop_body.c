/* A case label that is the whole branch of an if, or the whole body of a loop, in its switch's body: OpenSSL's
   evp_test.c reads an -in_place argument that names no mode as a chunk size, `if ((process_mode_in_place =
   evp_test_process_mode(opt_arg())) == -1) case OPT_DATA_CHUNK: if (!opt_int(opt_arg(), &data_chunk_size)) return 0;`.
   The parser reads the label as a statement of its own, the if's branch, and the statement C's label labels as the
   next one: the converter writes C's braces around both, which makes the label one nested in a statement of its
   switch, which becomes the function's, and the switch's case jumps to it. The converter wrote them as they are: "a
   case label is a statement of its switch's body: nested in another statement it means nothing where every case ends
   with a break". */
#include <stdlib.h>
#include <string.h>

enum option { OPT_MODE, OPT_CHUNK, OPT_NAME, OPT_ERR };

static int mode = 0, chunk = 0;
static const char *name = NULL;

static int parse_mode(const char *arg)
{
    return strcmp(arg, "in") == 0 ? 1 : strcmp(arg, "out") == 0 ? 2 : -1;
}

static int parse_int(const char *arg, int *value)
{
    char *end;
    long v = strtol(arg, &end, 10);
    if (*arg == 0 || *end != 0)
        return 0;
    *value = (int)v;
    return 1;
}

static int parse_option(enum option o, const char *arg)
{
    switch (o) {
    case OPT_MODE:
        if ((mode = parse_mode(arg)) == -1)
        case OPT_CHUNK:
            if (!parse_int(arg, &chunk))
                return 0;
        break;
    case OPT_NAME:
        name = arg;
        break;
    default:
    case OPT_ERR:
        return 0;
    }
    return 1;
}

/* a loop's body, which case 1 runs into (the loop runs on), a branch on the if's line, a for's body and an else */
static int count(int kind, int n)
{
    int total = 0;
    switch (kind) {
    case 0:
        while (n-- > 0)
        case 1:
            total += 2; /* the loop's body, and case 1's */
        break;
    case 2:
        if (n > 5) case 3: total = 100;
        break;
    case 4:
        for (; n > 0; --n)
        case 5:
            total += 10;
        break;
    case 6:
        if (n)
            total = 1;
        else
        case 7:
            total = 2;
        break;
    }
    return total;
}

int main(void)
{
    if (!parse_option(OPT_MODE, "in") || mode != 1 || chunk != 0)
        return 1;
    if (!parse_option(OPT_MODE, "7") || mode != -1 || chunk != 7)
        return 2;
    if (parse_option(OPT_MODE, "x") || !parse_option(OPT_CHUNK, "12") || chunk != 12 || parse_option(OPT_CHUNK, "z"))
        return 3;
    if (!parse_option(OPT_NAME, "n") || strcmp(name, "n") != 0)
        return 4;
    if (parse_option(OPT_ERR, "") || parse_option((enum option)9, ""))
        return 5;
    if (count(0, 3) != 6 || count(1, 3) != 8 || count(2, 6) != 100 || count(2, 1) != 0 || count(3, 0) != 100)
        return 6;
    if (count(4, 2) != 20 || count(5, 2) != 20 || count(6, 1) != 1 || count(6, 0) != 2 || count(7, 1) != 2)
        return 7;
    return 0;
}
