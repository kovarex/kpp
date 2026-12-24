#pragma once
#include <functional>
#include <unordered_map>
namespace app
{
using std::unordered_map;
struct Key
{
  int id = 0;
  bool operator==(const Key& other) const { return id == other.id; }
};
}
namespace std
{
template <> struct hash<app::Key>
{
  size_t operator()(const app::Key& key) const { return size_t(key.id); }
};
}
