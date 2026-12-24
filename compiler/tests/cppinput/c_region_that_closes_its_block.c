#include <string.h>

/* A region of #if lines that closes the block it stands in and opens the else's, with code of one platform in it
   (OpenSSL's addr_strings, crypto/bio/bio_addr.c): each platform has the whole if statement. */
#define HAVE_NAMES

static int named, numbered;

static void describe(int known, const char **name, const char **number)
{
    if (known) {
#ifdef HAVE_NAMES
        int failed = 0;

        if (named < 0) {
#ifdef _WIN32
            if (named < -1) {
                failed = 2;
            } else
#endif
            {
                failed = 1;
            }
        }
        if (name != NULL)
            *name = failed ? "failed" : "name";
        if (number != NULL)
            *number = "number";
        ++named;
    } else {
#endif
        if (name != NULL)
            *name = "unknown";
        if (number != NULL) {
            *number = "none";
            ++numbered;
        }
    }
}

/* One that closes its block and goes on after it, into another. */
static int total(int first, int second)
{
    int count = 0;
    if (first) {
        count += 1;
#ifdef HAVE_NAMES
#ifdef _WIN32
        if (second)
            count += 0;
        else
#endif
            count += 10;
    }
    count += 100;
    if (second) {
#endif
        count += 1000;
    }
    return count;
}

/* One platform's closes it, the other has none. */
static int part(int first)
{
    int count = 0;
    if (first) {
        count += 1;
#ifndef _WIN32
    } else {
        count += 10;
#endif
        count += 100;
    }
    return count;
}

/* Two regions of one platform: the second closes what the first opens. */
static int repeated(int times)
{
    int count = 0;
#ifndef _WIN32
    do {
#endif
        count += 1;
        count += 10;
#ifndef _WIN32
    } while (--times > 0);
#endif
    count += 100;
    return count + times;
}

/* A region that opens one block on one platform and two on the other. */
static int nested(int first, int second)
{
    int count = 0;
#ifdef _WIN32
    if (first > second) {
#else
    while (first > 0) {
        --first;
        if (second) {
#endif
            count += 1;
        }
#ifndef _WIN32
    }
#endif
    return count;
}

int main(void)
{
    const char *name = NULL, *number = NULL;
    describe(1, &name, &number);
    if (strcmp(name, "name") != 0 || strcmp(number, "number") != 0 || named != 1 || numbered != 0)
        return 1;
    describe(0, &name, &number);
    if (strcmp(name, "unknown") != 0 || strcmp(number, "none") != 0 || named != 1 || numbered != 1)
        return 2;
    if (total(0, 0) != 100 || total(1, 0) != 111 || total(0, 1) != 1100)
        return 3;
#ifdef _WIN32
    if (part(1) != 101 || part(0) != 0 || repeated(3) != 114 || nested(2, 1) != 1 || nested(2, 3) != 0)
        return 4;
#else
    if (part(1) != 1 || part(0) != 110 || repeated(3) != 133 || nested(2, 1) != 2 || nested(2, 0) != 0)
        return 4;
#endif
    return 0;
}
