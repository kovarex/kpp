/* A function whose return type its declaration defines, which C allows and C++ does not (curl's content_encoding.c:
   `static enum { GZIP_OK, GZIP_BAD, GZIP_UNDERFLOW } check_gzip_header(...)`): the type's definition a declaration of its
   own, then the function, its return type the type by name, an unnamed type named after the function. The parser read
   such a function as a variable, its body as the variable's braced initializer, which did not parse. */
static enum {
  CHECK_OK,
  CHECK_BAD,
  CHECK_SHORT
} check_header(const unsigned char *data, int length)
{
  if (length < 2)
    return CHECK_SHORT;
  return data[0] == 0x1f && data[1] == 0x8b ? CHECK_OK : CHECK_BAD;
}

static struct point { int x, y; } point_at(int x, int y)
{
  struct point p;
  p.x = x;
  p.y = y;
  return p;
}

static inline enum mode { MODE_READ, MODE_WRITE } mode_of(int writing)
{
  return writing ? MODE_WRITE : MODE_READ;
}

int main(void)
{
  static const unsigned char gzip[] = {0x1f, 0x8b}, other[] = {1, 2};
  struct point at = point_at(3, 4);
  if (check_header(gzip, 2) != CHECK_OK || check_header(other, 2) != CHECK_BAD || check_header(gzip, 1) != CHECK_SHORT)
    return 1;
  switch (check_header(gzip, 1))
  {
  case CHECK_OK:
  case CHECK_BAD:
    return 2;
  case CHECK_SHORT:
    break;
  }
  if (at.x != 3 || at.y != 4)
    return 3;
  if (mode_of(1) != MODE_WRITE || mode_of(0) != MODE_READ)
    return 4;
  return 0;
}
