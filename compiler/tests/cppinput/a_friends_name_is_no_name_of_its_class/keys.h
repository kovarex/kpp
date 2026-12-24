#pragma once
inline int hashOf(unsigned long long value) { return int(value) + 1; }
inline int hashOf(int value) { return value + 2; }
namespace store
{
  struct Key
  {
    unsigned long long value;
    friend int hashOf(const Key& key) { return hashOf(key.value) * 2; }
    int both() const { return hashOf(this->value) + hashOf(*this); }
    friend int mixed(const Key& key, int more);
  };
  inline int mixed(const Key& key, int more) { return hashOf(key) + hashOf(more); }
}
int fromOther();
