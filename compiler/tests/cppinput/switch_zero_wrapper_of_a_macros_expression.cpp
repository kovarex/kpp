// cppinput: a logging macro's expression wrapped in `switch (0) case 0: default:` (abseil's LOG, CHECK and VLOG), which
// makes the macro's use one statement that takes no `else` after it: the expression alone, and an `else` after the use
// stays the `if`'s around it. VLOG's switch declares a variable, the literal it is given. In a switch of the file's,
// the wrapper's labels were its cases.
struct Stream
{
  Stream& operator<<(int v) { total += v; return *this; }
  static int total;
};
int Stream::total = 0;

struct Voidify { void operator&&(const Stream&) const {} };
static Stream& stream() { static Stream s; return s; }
static const char* compare(int a, int b) { return a == b ? nullptr : "differ"; }

#define CONDITION(condition) switch (0) case 0: default: !(condition) ? (void)0 : Voidify() &&
#define LOG_ALWAYS() CONDITION(true) stream()
#define LOG_IF(condition) CONDITION(condition) stream()
#define VLOG(level) switch (const int verbose_level = (level)) case 0: default: LOG_IF(verbose_level <= 2) << verbose_level
#define CHECK_EQ(a, b) while (const char* differ = compare(a, b)) CONDITION(true) failed(differ)

static int failures = 0;
static Stream& failed(const char* text) { failures += text[0] == 'd'; throw failures; }

static int total()
{
  int t = Stream::total;
  Stream::total = 0;
  return t;
}

// The else is the outer if's: with a false, b's value decides nothing and the else runs.
static int dangling(bool a, bool b)
{
  int other = 0;
  if (a)
    LOG_IF(b) << 1;
  else
    other = 10;
  return total() + other;
}

static int danglingVerbose(bool a)
{
  int other = 0;
  if (a) VLOG(3) << 100; else other = 10;
  if (a) VLOG(1) << 100; else other += 20;
  return total() + other;
}

static int danglingCheck(bool a, int x)
{
  int other = 0;
  if (a)
    CHECK_EQ(x, 1) << 5;
  else
    other = 10;
  return other;
}

static int inSwitch(int kind)
{
  int result = 0;
  switch (kind)
  {
    case 0:
      LOG_ALWAYS() << 1;
      result = 1;
      break;
    case 1:
      VLOG(2) << 2;
    default:
      LOG_ALWAYS() << 4;
      break;
  }
  return total() * 10 + result;
}

static int inLoop()
{
  for (int i = 0; i < 5; ++i)
  {
    LOG_IF(i % 2 == 1) << i;
    if (i == 3)
      break;
  }
  return total();
}

int main()
{
  if (dangling(true, true) != 1 || dangling(true, false) != 0 || dangling(false, true) != 10 || dangling(false, false) != 10)
    return 1;
  if (danglingVerbose(true) != 101 || danglingVerbose(false) != 30)
    return 2;
  if (danglingCheck(true, 1) != 0 || danglingCheck(false, 2) != 10)
    return 3;
  try
  {
    danglingCheck(true, 2);
    return 4;
  }
  catch (int)
  {
  }
  if (failures != 1)
    return 5;
  if (inSwitch(0) != 11 || inSwitch(1) != 80 || inSwitch(2) != 40)
    return 6;
  if (inLoop() != 4)
    return 7;
  return 0;
}
