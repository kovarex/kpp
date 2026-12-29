#pragma once
#include "hash.h"
template <typename K>
struct Keys
{
  K key;
  unsigned hash() const { return typeHash(key); }
  unsigned weight() const { return weigh(key); }
  template <typename T> static unsigned both(const T& t, int more) { return typeHash(t, more); }
  static unsigned plain(int v) { return v + 1; }
};
namespace lib
{
  template <typename K> unsigned rated(const K& key) { return rate(key); }
}
