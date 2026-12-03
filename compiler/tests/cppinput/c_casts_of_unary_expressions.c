/* A cast of a unary expression whose operator is a binary one's too (`&`, `*`, `+`, `-`): libpng's byte order test,
   `*(png_const_bytep) & le` (png.c's png_get_uint_32 check), which a parse that does not know the parenthesized name
   for a type reads as a binary `&` after it, and kpp too ("the type ... used as a value"). The conversion gives the
   unary expression parentheses of its own where the name is a type, `*(bytes_t)(& le)`, to the end of C's
   cast-expression (C11 6.5.4: its postfix operators too, `(count_t) - values[1]`), each cast of a chain its own
   (`(byte_t) * (bytes_t) & le`); a parenthesized value before the operator stays a binary expression (`(x) - 1`). */
typedef unsigned char byte_t;
typedef const unsigned char* bytes_t;
typedef int count_t;

struct pair
{
  int first;
  int second;
};

static int firstByte(unsigned int value)
{
  return *(bytes_t) & value;
}

int main(void)
{
  unsigned int le = 1;
  int little = *(bytes_t) & le;
  byte_t low = (byte_t) * (bytes_t) & le;
  int x = 5;
  int values[3] = {7, 8, 9};
  struct pair pair = {3, 4};
  int* p = &x;
  count_t negative = (count_t) - x;
  count_t positive = (count_t) + x * 2;
  count_t dereferenced = (count_t) * p + 1;
  count_t element = (count_t) - values[1];
  count_t member = (count_t) - pair.second * 2;
  count_t difference = (x) - 1;
  if (little != firstByte(1) || low != (byte_t)little || negative != -5 || positive != 10 || dereferenced != 6 || element != -8 ||
      member != -8 || difference != 4)
    return 1;
  return 0;
}
