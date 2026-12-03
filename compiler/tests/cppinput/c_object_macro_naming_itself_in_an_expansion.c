/* An object-like macro whose body names itself, met inside another macro's expansion: C replaces its name once there too
   (C11 6.10.3.4p2), as at a use in the code. The converter marked the name in its rescan of the object macro's body, a
   pass that changed nothing else and so gave back its text unmarked, and the outer rescan replaced the name again, to
   its 16th pass: addLevel(0) was 0 + level + 16, a wrong value that compiles, and forEach's step(x) was
   ctx->ctx->...->step(x) (SDL3's hidapi: libudev's udev_list_entry_foreach, which calls udev_list_entry_get_next, which
   SDL_hidapi_linux.h defines as `udev_ctx->udev_list_entry_get_next`). */
typedef struct Symbols
{
    int (*step)(int);
} Symbols;

static int stepOne(int x)
{
    return x + 1;
}

static Symbols symbols = {stepOne};
static const Symbols *ctx;
static int level = 1;

static int counter(void)
{
    return 1;
}

#define level (level + 1)
#define counter() (counter() + 1)
#define step ctx->step
#define addLevel(a) ((a) + level)
#define addCounter(a) ((a) + counter())
#define forEach(x, first) for (x = first; x < 5; x = step(x))

int main(void)
{
    ctx = &symbols;
    if (level != 2 || addLevel(0) != 2)
        return 1;
    if (counter() != 2 || addCounter(0) != 2)
        return 2;
    int count = 0;
    int i;
    forEach(i, 0) {
        ++count;
    }
    if (count != 5)
        return 3;
    return 0;
}
