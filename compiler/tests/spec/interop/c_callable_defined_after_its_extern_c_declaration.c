/* The C side of c_callable_defined_after_its_extern_c_declaration.kpp: calls what kpp defines there. Returns 0, or the
   number of the first check that failed. */
typedef struct { int a, b, c; } S12;
typedef struct { long long a, b, c; } S24;
typedef struct { double x, y; } D2;

int kppTakeS12(S12 s);
long long kppTakeS24(S24 s);
double kppTakeD2(D2 s);
S24 kppMakeS24(long long a);

int checkDefinedInKpp(void)
{
  S12 s12 = {1, 2, 3};
  S24 s24 = {4, 5, 6};
  D2 d2 = {7, 8};
  if (kppTakeS12(s12) != 123) return 1;
  if (kppTakeS24(s24) != 456) return 2;
  if (kppTakeD2(d2) != 78) return 3;
  s24 = kppMakeS24(9);
  if (s24.a != 9 || s24.b != 10 || s24.c != 11) return 4;
  return 0;
}
