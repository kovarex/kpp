/* A void* given to a pointer to an unnamed struct: kpp, as C++, asks for the cast C's conversion makes, and the type has
   no name to write, the parser's (`__anon20_...`) none the program has. SDL3's evdev code allocates its touch data,
   `struct { ... } *touchscreen_data;` in SDL_evdevlist_item, and the slots in it, `item->touchscreen_data =
   SDL_calloc(1, sizeof(*item->touchscreen_data));`: the cast names the type by what the value is assigned to,
   `(decltype(item->touchscreen_data))`, as that is written (its member accesses, a pointer to const's too). */
#include <stdlib.h>

struct device
{
    int count;
    struct
    {
        int max;
        struct
        {
            int x, y;
        } *slots;
    } *touch;
    const struct
    {
        int code;
    } *keys;
};

static void *make(size_t size)
{
    return calloc(1, size);
}

int main(void)
{
    struct device d = { 0 };
    struct device *p = &d;
    int i;
    p->touch = calloc(1, sizeof(*p->touch));
    p->touch->max = 3;
    p->touch->slots = calloc(p->touch->max, sizeof(*p->touch->slots));
    d.keys = make(2 * sizeof(*d.keys));
    for (i = 0; i < p->touch->max; ++i)
        p->touch->slots[i].y = i * 2;
    if (d.touch->slots[2].y != 4 || d.keys[1].code != 0)
        return 1;
    free(p->touch->slots);
    free(p->touch);
    free((void *)d.keys);
    return 0;
}
