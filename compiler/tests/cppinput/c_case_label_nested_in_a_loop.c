/* Case labels nested in a loop of their switch's body (Duff's device): SDL3's DUFFS_LOOP4 (SDL_blit.h), which its
   blitters use, written out at its uses, and SDL_memset4's in its code. A kpp case label is a statement of its switch's
   body: each nested one becomes a label of the function, and the switch gets a case that jumps to it. The converter
   wrote them as they are: "a case label is a statement of its switch's body: nested in another statement it means
   nothing". A break in the loop leaves the loop, in an expansion too. */
#define FALLTHROUGH __attribute__((__fallthrough__))

#define DUFFS_LOOP4(pixel_copy_increment, width) \
    {                                            \
        int n = (width + 3) / 4;                 \
        switch (width & 3) {                     \
        case 0:                                  \
            do {                                 \
                pixel_copy_increment;            \
                FALLTHROUGH;                     \
            case 3:                              \
                pixel_copy_increment;            \
                FALLTHROUGH;                     \
            case 2:                              \
                pixel_copy_increment;            \
                FALLTHROUGH;                     \
            case 1:                              \
                pixel_copy_increment;            \
            } while (--n > 0);                   \
        }                                        \
    }

#define UNTIL_NEGATIVE(values, count, seen)                                                                  \
    {                                                                                                        \
        int n = (count + 1) / 2;                                                                             \
        switch (count % 2) {                                                                                 \
        case 0: do { if (*values < 0) break; ++values; ++seen;                                               \
        case 1:      if (*values < 0) break; ++values; ++seen; } while (--n > 0);                            \
            seen += 100;                                                                                     \
        }                                                                                                    \
    }

/* (an #include after the macros, as SDL_blit.h's are a header's, keeps their uses expansions of the conversion: a use
   is written out before the conversion reads the file only where no #include since its macro's #define may define it
   again) */
#include <stddef.h>

static int copyTwice(const int *src, int *dst, int width)
{
    int copied = 0;
    DUFFS_LOOP4(
    {
        *dst++ = *src++;
        ++copied;
    }, width);
    DUFFS_LOOP4(++copied, width);
    return copied;
}

static void fill(unsigned *p, unsigned value, int words)
{
    int n = (words + 3) / 4;
    if (words == 0)
        return;
    switch (words % 4) {
    case 0:
        do {
            *p++ = value;
            FALLTHROUGH;
        case 3:
            *p++ = value;
            FALLTHROUGH;
        case 2:
            *p++ = value;
            FALLTHROUGH;
        case 1:
            *p++ = value;
        } while (--n);
    }
}

static int untilNegative(const int *values, int count)
{
    int seen = 0;
    int n = (count + 1) / 2;
    switch (count % 2) {
    case 0:
        do {
            if (*values < 0)
                break;
            ++values;
            ++seen;
        case 1:
            if (*values < 0)
                break;
            ++values;
            ++seen;
        } while (--n > 0);
        seen += 100;
    }
    return seen;
}

static int untilNegativeByMacro(const int *values, int count)
{
    int seen = 0;
    UNTIL_NEGATIVE(values, count, seen);
    return seen;
}

int main(void)
{
    int src[9] = {1, 2, 3, 4, 5, 6, 7, 8, 9}, dst[9] = {0};
    unsigned words[7] = {0};
    int values[5] = {1, 2, -1, 4, 5};
    if (copyTwice(src, dst, 7) != 14 || dst[6] != 7 || dst[7] != 0)
        return 1;
    if (copyTwice(src, dst, 0) != 8) /* Duff's device runs a width of 0 four times, as C's does */
        return 2;
    fill(words, 7u, 6);
    if (words[0] != 7 || words[5] != 7 || words[6] != 0)
        return 3;
    if (untilNegative(values, 5) != 102 || untilNegative(values, 1) != 101)
        return 4;
    if (untilNegativeByMacro(values, 5) != 102 || untilNegativeByMacro(values, 1) != 101)
        return 5;
    return 0;
}
