#pragma once
struct Shared
{
  int id;
  operator unsigned long long() const { return 7; }
};
enum class Kind : unsigned { Small = 4, Large = 5 };
template <typename T> struct Box { T held; operator unsigned long long() const { return 8; } };
using Alias = Shared;
namespace lib
{
  struct Item { int id; struct Part { int n; operator unsigned long long() const { return 9; } }; operator unsigned long long() const { return 6; } };
  namespace deep { struct Far { int id; operator unsigned long long() const { return 5; } }; }
}
