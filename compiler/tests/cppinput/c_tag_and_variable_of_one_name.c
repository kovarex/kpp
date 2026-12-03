/* A struct tag that a variable of the library names too: C keeps tags apart from other names, kpp has one name for both,
   so the tag is written with its keyword after it, `struct handler_struct`, wherever `struct` names it. curl's vtls.h has
   `struct Curl_ssl { ... };` and `extern const struct Curl_ssl *Curl_ssl;`, vtls.c the variable's definition. The struct
   followed by a declaration of the variable keeps its name (a class declaring an object of its own name goes unnamed);
   a variable of the name is not private for the struct's being so, a function of the name returns its renamed type. */
struct handler
{
  int id;
  const char *name;
};
extern const struct handler *handler;

union value
{
  int number;
  float real;
};
static int value(union value v)
{
  return v.number;
}

static const struct handler first = {1, "first"};
const struct handler *handler = &first;

static struct pair { int first, second; } pair(int first, int second)
{
  struct pair p;
  p.first = first;
  p.second = second;
  return p;
}

static int identify(const struct handler *h)
{
  return h->id;
}

int main(void)
{
  struct handler local = {2, "local"};
  union value v;
  v.number = 3;
  if (identify(handler) != 1 || handler->name[0] != 'f')
    return 1;
  if (identify(&local) != 2 || sizeof(struct handler) != sizeof(local))
    return 2;
  if (value(v) != 3)
    return 3;
  if (pair(4, 5).second != 5)
    return 4;
  return 0;
}
