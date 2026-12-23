// cppinput: a switch without a default over an enumeration that leaves enumerators out, whose values C++ lets fall out of it, gets an empty default, since a kpp enum's names every value or has one and an unscoped enumeration's is a likely slip; a switch that names every value, one of them by another enumerator of it, one that has a default, one whose labels a macro writes and one over a number whose cases are enumerators stay as they are
enum class Phase { None, Start, Run, Stop, Count, First = Start };
enum class Level : unsigned char { Low, High, Lowest = Low, Highest = High };
enum Size { Small, Medium = 4, Large, Biggest = Large };

namespace inner
{
struct Holder
{
  enum class Kind { A, B, C };
  Kind kind = Kind::C;
};
}
using Kind = inner::Holder::Kind;

static int stepOf(Phase p)
{
  int step = 100;
  switch (p)
  {
    case Phase::Start:
      step = 1;
      break;
    case Phase::Run:
    case Phase::Stop:
      step = 2;
      break;
  }
  return step;
}

static int levelOf(Level l)
{
  switch (l)
  {
    case Level::Low: return 1;
    case Level::High: return 2;
  }
  return 3;
}

static int kindOf(const inner::Holder& h)
{
  int n = 5;
  switch (h.kind) { case Kind::A: n = 1; break; case (inner::Holder::Kind::B): n = 2; }
  return n;
}

static int runs(Phase p)
{
  using enum Phase;
  switch (p)
  {
    case Run:
      return 7;
  }
  return 8;
}

static int both(Phase p, Level l)
{
  int n = 0;
  switch (p)
  {
    case Phase::Run:
      switch (l)
      {
        case Level::High:
          n = 5;
          break;
      }
      n += 10;
      break;
    default:
      n = 3;
  }
  return n;
}

static int sizeOf(const Size& s)
{
  switch ((s))
  {
    case Small:
      return 1;
    case Size::Medium:
      return 2;
  }
  return 3;
}

static int allSizes(Size s)
{
  switch (s)
  {
    case Small: return 1;
    case Medium: return 2;
    case Biggest: return 3;
  }
  return 4;
}

static int numberOf(Size s)
{
  switch (int(s))
  {
    case Small: return 1;
    case 5: return 2;
  }
  return 3;
}

static Phase after(Phase p) { return p == Phase::Start ? Phase::Run : Phase::None; }

static int following(Phase p)
{
  switch (Phase q = after(p))
  {
    case Phase::Run:
      return q == Phase::Run ? 1 : 0;
  }
  return 2;
}

// (a macro that writes labels, by another's too, may name the rest; one that writes none is none)
#define EACH_LEVEL(X) X(Low, 4) X(High, 6)
#define LEVEL_CASE(name, value) case Level::name: return value;
#define REST_OF_SIZES Medium: case Large
#define ADD(n) sum += (n)

static int levelByMacro(Level l)
{
  switch (l)
  {
    EACH_LEVEL(LEVEL_CASE)
  }
  return 0;
}

static bool anySize(Size s)
{
  switch (s)
  {
    case Small:
    case REST_OF_SIZES:
      return true;
  }
  return false;
}

static int added(Phase p)
{
  int sum = 1;
  switch (p)
  {
    case Phase::Run:
      ADD(2);
      break;
  }
  return sum;
}

int main()
{
  if (stepOf(Phase::First) != 1 || stepOf(Phase::Stop) != 2 || stepOf(Phase::Count) != 100 || stepOf(Phase::None) != 100)
    return 1;
  if (levelOf(Level::Lowest) != 1 || levelOf(Level::Highest) != 2)
    return 2;
  if (kindOf(inner::Holder{}) != 5 || kindOf(inner::Holder{Kind::B}) != 2)
    return 3;
  if (runs(Phase::Run) != 7 || runs(Phase::Stop) != 8)
    return 4;
  if (sizeOf(Small) != 1 || sizeOf(Medium) != 2 || sizeOf(Large) != 3 || allSizes(Medium) != 2 || allSizes(Large) != 3)
    return 5;
  if (numberOf(Small) != 1 || numberOf(Large) != 2 || numberOf(Medium) != 3 || following(Phase::Start) != 1 || following(Phase::Stop) != 2)
    return 6;
  if (levelByMacro(Level::Low) != 4 || levelByMacro(Level::High) != 6 || !anySize(Large) || added(Phase::Run) != 3 || added(Phase::Stop) != 1)
    return 8;
  return both(Phase::Run, Level::Low) == 10 && both(Phase::Run, Level::High) == 15 && both(Phase::Stop, Level::Low) == 3 ? 0 : 7;
}
