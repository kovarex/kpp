// cppinput: a namespace-scope object `T name(args);` whose type is a file's alias that another file declares too: the alias
// is renamed with the file's name, and `name = T(args)` names it so on both sides (Unreal's Statistics.cpp,
// `FCounterAtomicInt GCachePutCount(TEXT("..."), TraceCounterDisplayHint_None);`)
#pragma once
template<class T> struct Counter
{
  Counter(const char* name, T start) : name(name), value(start) {}
  const char* name;
  T value;
};
struct Traces
{
  using FCounter = Counter<int>;
};
template<class T> struct Holder
{
  Holder(T* held, int extra) : held(held), extra(extra) {}
  T* held;
  int extra;
};
