/* A macro that names itself in its body, as a wrapper of the function of its name: stb_image's (SDL3's SDL_stb.c)
   `#define stbi__err(x,y) stbi__err(y)`, with STBI_FAILURE_USERMSG. C replaces a macro's name no more while it rescans
   the macro's replacement (C11 6.10.3.4p2), nor the name of a macro whose replacement that one is nested in. The
   converter replaced it again in each pass of its rescan, to the 16th: grow(1) was grow with sixteen `+ 1`s,
   report("a", "b") report(), and ping and pong expanded each other. A macro's arguments have their macros replaced
   first, where the use stands, so that MAX(MAX(a, b), c) in a macro's body replaces both. */
static int grow(int n)
{
    return n * 10;
}

static int report(const char *message)
{
    return message[0];
}

static int ping(int n)
{
    return n;
}

static int pong(int n)
{
    return n + 100;
}

#define grow(n) grow((n) + 1)
#define twice(n) (grow(n) + grow(n))
#define growTwice(n) grow(grow(n))
#define report(code, message) report(message)
#define ping(n) pong((n) + 1)
#define pong(n) ping((n) * 2)
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define MAX3(a, b, c) MAX(MAX(a, b), c)

int main(void)
{
    if (grow(1) != 20) /* grow(2) */
        return 1;
    if (twice(1) != 40)
        return 2;
    if (grow(grow(1)) != 210) /* grow(grow(2) + 1) */
        return 3;
    if (growTwice(1) != 210)
        return 4;
    if (report("a", "b") != 'b')
        return 5;
    if (ping(1) != 4 || pong(1) != 103) /* ping(((1) + 1) * 2), pong(((1) * 2) + 1) */
        return 6;
    if (MAX3(1, 5, 3) != 5)
        return 7;
    return 0;
}
