// cppinput: more forms of an operator!= that negates its ==: of named casts, whose `<` and `>` are no operators (Unreal's
// EStateTreeTransitionPriority), of the operators called on a member by name (TSharedStruct), of nullptr, a nullptr_t's
// one value (TWeakInterfacePtr), after an assert of `this` (FCommonInputActionDataBase), of statements ending in a return
// negated by De Morgan's laws (TGuardedInt), and those of classes in a function's body, defaulted or without an == (FTrackInfo)
#include <cassert>
#include <cstddef>

enum class Priority : unsigned char
{
  Low,
  High
};
inline bool operator==(const Priority a, const Priority b) { return static_cast<unsigned char>(a) == static_cast<unsigned char>(b); }
inline bool operator!=(const Priority a, const Priority b) { return static_cast<unsigned char>(a) != static_cast<unsigned char>(b); }

struct Inner
{
  int value;
  bool operator==(const Inner& other) const { return value % 10 == other.value % 10; }
  bool operator!=(const Inner& other) const { return !(*this == other); }
};

struct Shared
{
  Inner inner;
  bool operator==(const Shared& other) const { return inner.operator==(other.inner); }
  bool operator!=(const Shared& other) const { return inner.operator!=(other.inner); }
};

struct Weak
{
  int* object = nullptr;
  bool operator==(std::nullptr_t) const { return !object || *object == 0; }
  bool operator!=(std::nullptr_t) const { return !(*this == nullptr); }
};

struct Data
{
  int name;
  bool operator==(const Data& other) const { return name == other.name; }
  bool operator!=(const Data& other) const
  {
    assert(this);
    return !(*this == other);
  }
};

struct Guarded
{
  bool valid;
  int value;
  bool operator==(const Guarded other) const
  {
    if (valid != other.valid)
    {
      return false;
    }
    return !valid || value == other.value;
  }
  bool operator!=(const Guarded other) const
  {
    if (valid != other.valid)
    {
      return true;
    }
    return valid && value != other.value;
  }
};

int tracks()
{
  struct Track
  {
    int mode;
    int samples;
    bool operator!=(const Track& other) const { return (mode != other.mode) || (samples != other.samples); }
  };
  struct Tested
  {
    int key;
    bool operator==(const Tested&) const = default;
    bool operator!=(const Tested&) const = default;
  };
  Track a{1, 2}, b{1, 3};
  Tested c{1}, d{2};
  return (a != b) + !(a != a) + (c != d) + !(c != c);
}

int main()
{
  int zero = 0, one = 1;
  Weak none, empty{&zero}, full{&one};
  Guarded bad{false, 1}, alsoBad{false, 2}, good{true, 1}, better{true, 2};
  Data first{1}, second{2};
  bool enums = Priority::Low != Priority::High && !(Priority::Low != Priority::Low);
  bool shared = Shared{{1}} != Shared{{2}} && !(Shared{{1}} != Shared{{11}});
  bool weak = !(none != nullptr) && !(empty != nullptr) && full != nullptr;
  bool guarded = !(bad != alsoBad) && bad != good && good != better && !(good != good);
  return enums && shared && weak && guarded && first != second && !(first != first) && tracks() == 4 ? 0 : 1;
}
