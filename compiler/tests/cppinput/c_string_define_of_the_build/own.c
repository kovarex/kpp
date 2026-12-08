/* A file that defines LIBDIR itself: its uses are its own definition's. */
#undef LIBDIR
#define LIBDIR "/own"

const char *own_dir(void)
{
    return LIBDIR "/x";
}
