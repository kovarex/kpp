// cppinput: a name that one case of a switch declares and a later one has: C++'s switch is one scope, kpp's cases are
// one each, and all see what the body declares before its first label, so the declaration is written there (until
// 2026-12-29 "'x' is not declared"): a variable without an initializer, a static one of a literal, a type, an
// enumeration. A case's own stays.
struct Point { int x, y; };
int count = 100;

static int one(int n)
{
  switch (n) { case 0: int x; x = 1; return x; case 1: x = 2; return x + 5; }
  return 0;
}
static int two(int n)
{
  int total = 0;
  switch (n)
  { // of a number
    case 0:
      total += count * 2;
      break;
    case 1:
      int left; // (what is left)
      left = 5;
      total += left;
      break;
    case 2:
      left = 7;
      total += left;
      break;
    case 3:
      int own;
      own = 9;
      total += own;
  }
  return total;
}
static int three(int n)
{
  int total = 0;
  for (int i = 0; i < 4; ++i)
    switch (n + i)
    {
      default:
        break;
      case 1:
        struct Pair { int a, b; };
        enum { Low = 3, High };
        using Number = long long;
        typedef unsigned char Byte;
        Pair pair;
        pair.a = Low;
        total += pair.a;
        break;
      case 2:
      {
        Pair other = {High, 2};
        total += other.a * other.b + int(sizeof(Number));
        break;
      }
      case 3:
        pair = {1, 2};
        total += pair.b + int(sizeof(Byte)) * 100;
    }
  return total;
}
static int four(int n)
{
  switch (n)
  {
    case 0:
    {
      int inner;
      inner = 3;
      return inner;
    }
    case 1:
      int inner, others[3];
      Point p;
      inner = 1;
      others[0] = 2;
      p.x = 4;
      [[fallthrough]];
    case 2:
      inner = 10;
      others[1] = 20;
      p.y = 30;
      switch (n)
      {
        case 1:
          static int calls = 5;
          static const char* const texts[] = {"none", "some"};
          return ++calls + inner + others[1] + p.y + int(texts[1][0]);
        case 2:
          return ++calls + inner;
        default:
          return int(texts[0][0]);
      }
  }
  return -1;
}

int main()
{
  bool right = one(0) == 1 && one(1) == 7 && one(2) == 0;
  right = right && two(0) == 200 && two(1) == 5 && two(2) == 7 && two(3) == 9;
  right = right && three(0) == 121 && three(1) == 121 && three(2) == 118 && three(3) == 102 && three(4) == 0;
  right = right && four(0) == 3 && four(1) == 181 && four(2) == 17 && four(3) == -1;
  return right ? 0 : 1;
}
