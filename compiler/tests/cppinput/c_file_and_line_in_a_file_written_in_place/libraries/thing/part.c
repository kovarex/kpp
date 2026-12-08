/* Written in place in main.c, which defines CHECK_HERE. */
static void part(void)
{
    CHECK_HERE("part.c", 4);
    check(__FILE__, __LINE__, "part.c", 5);
}
