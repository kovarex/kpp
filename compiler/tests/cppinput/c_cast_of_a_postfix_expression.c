/* A cast of a parenthesized expression that a postfix operator follows: C casts the whole postfix expression (a cast's
   operand is a cast-expression, C11 6.5.4), so `(Sint64)((Cursor*)userdata)->bytes->size`, from sdl-mixer's harness,
   casts the size. kpp reads `(T)(x)` as a call of the parenthesized type, as C++ does, and refuses an operator after it,
   so the conversion gives the postfix expression parentheses of its own: `(Sint64)(((Cursor*)userdata)->bytes->size)`,
   after `->`, `.`, `[`, a call and a postfix `++`. A parenthesized function's call (`(first)(&c)->size`) is no cast and
   stays as it is, and so does a cast to a keyword's type (`(int)(values)[1]`), which kpp reads as C does. */
typedef long long Sint64;
typedef struct bytes { long size; long items[3]; } bytes;
typedef struct cursor { const bytes* data; bytes copy; long (*get)(long); } cursor;
typedef enum kind { KIND_A, KIND_B } kind;

static long twice(long x)
{
  return 2 * x;
}

static const bytes* first(const cursor* c)
{
  return c->data;
}

static Sint64 size_of(void* userdata)
{
  return (Sint64)((cursor*)userdata)->data->size;
}

static Sint64 copied(const cursor* c)
{
  return (Sint64)(*c).copy.items[2];
}

static Sint64 got(const cursor* c)
{
  return (Sint64)(c)->get(4);
}

static kind kind_at(const long* p)
{
  return (kind)(p)[1];
}

static Sint64 bumped(long* p)
{
  return (Sint64)(p)[0]++;
}

int main(void)
{
  long values[2] = {7, 1};
  bytes b = {5, {1, 2, 3}};
  cursor c = {&b, {6, {4, 5, 6}}, twice};
  if (size_of(&c) != 5 || copied(&c) != 6 || got(&c) != 8 || kind_at(values) != KIND_B)
    return 1;
  if (bumped(values) != 7 || values[0] != 8)
    return 2;
  if ((first)(&c)->size != 5 || (int)(values)[1] != 1)
    return 3;
  return 0;
}
