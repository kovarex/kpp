// cppinput: an object at namespace or class scope whose parentheses give a floating number to a constructor's integer (Unreal's
// `static TAutoConsoleVariable<int32> CVarMaxTraceDistance(TEXT("..."), 1000.0, TEXT("..."), ECVF_RenderThreadSafe);`) is
// written `= T(args)`: braces refuse to narrow the number, where C++'s parentheses convert it
struct Variable
{
  Variable(const char*, int v) : value(v) {}
  int value;
};
template <typename T> class Setting
{
public:
  Setting(const char* n, const T& v, unsigned f = 0) : name(n), value(v), flags(f) {}
  Setting(unsigned f, const char* n, const T& v) : name(n), value(v), flags(f) {}
  const char* name;
  T value;
  unsigned flags;
};
struct Ratio
{
  Ratio(double v, int c) : value(v), count(c) {}
  double value;
  int count;
};
struct Limits
{
  static const Variable least;
};
const Variable Limits::least("least", -(2.5));
static Setting<int> distance("distance", 1000.0, 1);
static Setting<float> ratio("ratio", 1000.0, 1);
Setting<unsigned char> late(2, "late", 1e2);
const Variable plain("plain", 3);
static Ratio half(0.5f, 2);

int main()
{
  if (distance.value != 1000 || ratio.value != 1000.0f || late.value != 100 || late.flags != 2 || Limits::least.value != -2)
    return 1;
  return plain.value == 3 && half.value == 0.5 && half.count == 2 && distance.flags == 1 && ratio.flags == 1 ? 0 : 2;
}
