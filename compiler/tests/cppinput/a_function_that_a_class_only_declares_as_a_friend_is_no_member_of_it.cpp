// cppinput: a bare call of a function that its class, or a base, only declares as a friend is the function around the class, `this->` before it in no code: in a template and in a lambda, whose call is chosen for each instance, until 2026-12-30 `this->hashOf(value)`, "has no member 'hashOf'" (Unreal's PCGSplineMeshParams.cpp, its ParticleHandle.h). A member of the friend's name is found first
#include <cstdio>

template <typename T>
struct Handle;
template <typename T>
T* valueOf(Handle<T>* handle)
{
  return &handle->value;
}
template <typename T>
const T* valueOf(const Handle<T>* handle)
{
  return &handle->value;
}
template <typename T>
struct Handle
{
  T value = 3;
  template <typename U>
  friend U* valueOf(Handle<U>* handle);
  template <typename U>
  friend const U* valueOf(const Handle<U>* handle);
  T get() const { return *valueOf(this); }
  void set(T to) { *valueOf(this) = to; }
};

unsigned hashOf(int value)
{
  return unsigned(value);
}
struct Params
{
  int a = 1, b = 2;
  friend unsigned hashOf(const Params& key);
  unsigned plain() const { return hashOf(*this); }
  unsigned combined() const
  {
    unsigned hash = 0;
    auto combine = [&hash](const auto&... values) { ([&] { hash = hash * 10 + hashOf(values); }(), ...); };
    combine(a, b, 5);
    return hash;
  }
};
unsigned hashOf(const Params& key)
{
  return key.combined() + 1;
}
struct Named : Params
{
  template <typename... Ts>
  unsigned each(const Ts&... values) const
  {
    return (hashOf(values) + ... + 0u);
  }
};
struct Both
{
  int v = 4;
  friend int weigh(const Both& both);
  int weigh(int x) const { return 100 + x; }
  template <typename T>
  int member(T x) const
  {
    return weigh(x);
  }
};
int weigh(const Both& both)
{
  return both.v;
}

int main()
{
  Handle<int> handle;
  const int before = handle.get();
  handle.set(8);
  const Params params;
  printf("%d %d %u %u %u %d %d\n", before, handle.get(), params.plain(), params.combined(), Named().each(params, 7), Both().member(1), weigh(Both()));
  return before == 3 && handle.get() == 8 && params.plain() == 126 && params.combined() == 125 && Named().each(params, 7) == 133 && Both().member(1) == 101 &&
             weigh(Both()) == 4
           ? 0
           : 1;
}
