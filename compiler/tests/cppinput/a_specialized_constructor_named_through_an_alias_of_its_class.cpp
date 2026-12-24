// cppinput: a constructor specialized or defined through an alias of its class, `template<> FragmentRegistry::Registry() : kind(7) {}`
// with `using FragmentRegistry = Registry<Fragment>;` (Unreal's MassBitSetRegistry.cpp)
struct Fragment { static int kind() { return 7; } };
struct Tag { static int kind() { return 9; } };
namespace inner
{
  template<typename T>
  struct Registry
  {
    Registry() : kind(0) {}
    explicit Registry(int more);
    ~Registry();
    int kind;
    static int gone;
  };
  template<typename T> Registry<T>::Registry(int more) : kind(more) {}
  template<typename T> Registry<T>::~Registry() { gone += 1; }
  template<typename T> int Registry<T>::gone = 0;
}
using FragmentRegistry = inner::Registry<Fragment>;
using TagRegistry = inner::Registry<Tag>;
namespace inner
{
  template<> FragmentRegistry::Registry();
  template<>
  TagRegistry::Registry();
  template<> TagRegistry::Registry(int more);
  template<> TagRegistry::~Registry();
}
namespace inner
{
  template<>
  FragmentRegistry::Registry()
    : kind(Fragment::kind())
  {
  }
  template<> TagRegistry::Registry() : kind(Tag::kind()) {}
  template<> TagRegistry::Registry(int more) : kind(more * 100) {}
  template<> TagRegistry::~Registry() { gone += 10; }
}
int main()
{
  {
    FragmentRegistry a;
    TagRegistry b;
    inner::Registry<int> c;
    TagRegistry d(3);
    FragmentRegistry e(3);
    if (a.kind != 7 || b.kind != 9 || c.kind != 0 || d.kind != 300 || e.kind != 3)
      return 1;
  }
  return FragmentRegistry::gone == 2 && TagRegistry::gone == 20 && inner::Registry<int>::gone == 1 ? 0 : 2;
}
