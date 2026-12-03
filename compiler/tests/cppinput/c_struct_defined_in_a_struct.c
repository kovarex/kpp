/* A struct, a union or an enumeration defined in a struct: C declares its tag, and an enumeration's enumerators, in
   the scope around the outermost struct, the file's; kpp, as C++, in the struct's. So the conversion writes such a
   definition before the outermost struct, above the comment on it, and its name where it was. SDL3's Linux joystick
   driver has `struct hwdata_hat { int axis[2]; } *hats;` and `struct axis_correct { ... } abs_correct[ABS_MAX];` in
   its struct joystick_hwdata, which its functions name (`struct axis_correct *correct = &hwdata->abs_correct[i];`),
   and its evdev code an unnamed enumeration in an unnamed struct, `struct { enum { EVDEV_TOUCH_SLOTDELTA_NONE = 0, ...
   } delta; ... } *slots;`, whose member gets the enumeration's type as its first enumerator's: `decltype(DELTA_NONE)`.
   An unnamed enumeration in a struct with a name stays that struct's (c_enumerator_of_an_enumeration_in_a_struct), in a
   struct defined in another too, and a cast to one, C's conversion of an integer given to it (`= { 0 }`), names its
   type the same way, `decltype(holder::KIND_X)`. A packed struct's layout goes with it: #pragma pack's, and GCC's
   attribute after its closing brace, which is the struct's. */

/* The data of one device. */
struct device
{
    int count;
    // the hats, two axes each
    struct hat
    {
        int axis[2];
    } *hats;
    struct axis_correct
    {
        int use_deadzones;
        int coef[3];
    } correct[4];
    union value
    {
        int i;
        float f;
    } last;
    enum mode
    {
        MODE_IDLE,
        MODE_ACTIVE
    } state;
    struct
    {
        int max_slots;
        struct
        {
            enum
            {
                DELTA_NONE = 0,
                DELTA_DOWN,
                DELTA_UP
            } delta;
            int x, y;
        } slots[2];
    } touch;
    struct pair
    {
        struct point
        {
            int x, y;
        } first, second;
        enum
        {
            PAIR_OPEN,
            PAIR_CLOSED
        } closed;
    } span;
};

typedef struct holder
{
    enum
    {
        KIND_X,
        KIND_Y
    } kind;
    int n;
} holder;

#pragma pack(push, 1)
struct message
{
    char kind;
    struct body
    {
        char flags;
        int length;
    } content;
};
#pragma pack(pop)

struct frame
{
    char kind;
    struct header
    {
        char version;
        int length;
    } __attribute__((packed)) head;
};

static int sum(struct axis_correct *c)
{
    return c->use_deadzones + c->coef[0] + c->coef[1] + c->coef[2];
}

int main(void)
{
    struct device data = { 0 };
    struct hat h = { { 1, 2 } };
    struct axis_correct *correct = &data.correct[1];
    union value v;
    enum mode m = MODE_ACTIVE;
    struct point p = { 3, 4 };
    holder held = { 0 };
    data.hats = &h;
    correct->use_deadzones = 1;
    correct->coef[2] = 5;
    data.state = m;
    v.i = 7;
    data.last = v;
    data.touch.slots[1].delta = DELTA_UP;
    data.touch.slots[0].delta = 1;
    data.span.second = p;
    data.span.closed = PAIR_CLOSED;
    if (sum(correct) != 6 || data.hats->axis[1] != 2 || data.state != MODE_ACTIVE || data.last.i != 7)
        return 1;
    if (data.touch.slots[1].delta != 2 || data.touch.slots[0].delta != DELTA_DOWN || data.span.second.y != 4)
        return 2;
    if (data.span.closed != 1 || held.kind != KIND_X)
        return 3;
    held.kind = 1;
    if (held.kind != KIND_Y)
        return 4;
    if (sizeof(struct body) != 5 || sizeof(struct message) != 6 || sizeof(struct header) != 5 || sizeof(struct frame) != 6)
        return 5;
    return 0;
}
