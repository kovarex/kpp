/* Functions declared through a typedef of their function type, as SDL3's evdev keyboard code declares its key
   handlers (`typedef void(k_handler_fn)(SDL_EVDEV_keyboard_state *kbd, unsigned char value, char up_flag);`, then
   `static k_handler_fn K_HANDLERS;`, K_HANDLERS a macro of their names, `k_self, k_fn, k_spec, ...`): the typedef is
   a using of the function type, its name in parentheses or not, and such a declaration goes as any forward
   declaration of a function, the whole statement to its `;`, its names written or a macro's. The conversion wrote
   `private typedef voidparen_fn(...)` of a parenthesized name, `private ;` where the names were static and
   `extern "C"  = {};` where they were not, and kept the macro's, whose functions were then declared twice. */
typedef struct state
{
  int total;
} state;

typedef void(paren_fn)(state *s, int value);
static paren_fn first;

typedef void plain_fn(state *s);
static plain_fn third, fourth;

typedef int (counted_fn)(int);
counted_fn fifth;

#define HANDLERS\
  sixth, seventh

static paren_fn HANDLERS;
static paren_fn *handlers[2] = { HANDLERS };

static void first(state *s, int value)
{
  s->total += value;
}

static void third(state *s)
{
  s->total *= 2;
}

static void fourth(state *s)
{
  s->total *= 4;
}

int fifth(int x)
{
  return x;
}

static void sixth(state *s, int value)
{
  s->total -= value;
}

static void seventh(state *s, int value)
{
  s->total /= value;
}

int main(void)
{
  state s = {0};
  paren_fn *p = first;
  p(&s, 5);
  third(&s);
  fourth(&s);
  handlers[0](&s, 4);
  handlers[1](&s, 3);
  return fifth(s.total) == 12 ? 0 : 1;
}
