/* A global variable that the definition of a type its file keeps declares, an unnamed union's as SDL3's e_exp.c's
   `union { Uint64 u64; double d; } inf_union = {...};` or a named struct's: the file's, as its type is, with kpp's
   linkage, since no other file can declare it without the type. The declaration was `private extern "C"`, the type's
   `private` and the variable's C linkage, which kpp refuses together. A variable declared apart from the type's
   definition, of the type or another, keeps C's linkage. */
union
{
  unsigned long long u64;
  double d;
} inf_union = {
  0x7ff0000000000000ULL
};

struct Point
{
  int x, y;
} origin = { 1, 2 };

struct
{
  int count;
} totals;

static struct
{
  int count;
} hidden;

struct Point *last;

int shared = 4;

int main(void)
{
  totals.count = 2;
  hidden.count = 3;
  last = &origin;
  return inf_union.d > 1e308 && origin.x + origin.y == hidden.count && last->y == totals.count && shared == 4 ? 0 : 1;
}
