/* The C side of a_function_type_written_in_extern_c_is_cs.kpp. */
typedef struct { int a, b; } S8;
typedef struct { long long a, b, c; } S24;
typedef long long (*Visit)(S24 value, void *data);
typedef S8 (*Combine)(S8, S8);
typedef struct
{
  S8 (*combine)(S8, S8);
  Visit visit;
} Table;

long long callVisit(Visit visit, void *data)
{
  S24 value = {1, 2, 3};
  return visit(value, data);
}

S8 callCombine(Combine combine, S8 (*other)(S8, S8))
{
  S8 x = {1, 2}, y = {30, 40};
  return combine(x, other(y, y));
}

long long callTable(const Table *table, void *data)
{
  S8 x = {1, 2}, y = {3, 4};
  S8 z = table->combine(x, y);
  S24 value = {z.a, z.b, 7};
  return table->visit(value, data);
}

static S8 difference(S8 x, S8 y)
{
  S8 z = {x.a - y.a, x.b - y.b};
  return z;
}

static S8 product(S8 x, S8 y)
{
  S8 z = {x.a * y.a, x.b * y.b};
  return z;
}

Combine combineOfC(int which) { return which ? product : difference; }
