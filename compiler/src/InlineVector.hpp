#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <new>
#include <type_traits>

// A vector of trivially copyable elements whose first N are held in the object itself: a Subst of
// N pairs or fewer (most templates have 4 parameters or fewer) is made and copied without the heap,
// whose lock was a quarter of the resolve phase's waits at -j 32 (A-resolve-profile-plan.md), and so is the path to a part
// of a compile-time value (ConstPath).
template<typename T, uint32_t N>
class InlineVector
{
  static_assert(std::is_trivially_copyable_v<T>);

  void grow(uint32_t wanted)
  {
    uint32_t newCapacity = std::max(wanted, capacity * 2);
    T* bigger = static_cast<T*>(::operator new(sizeof(T) * newCapacity));
    memcpy(static_cast<void*>(bigger), items, sizeof(T) * count);
    if (items != inlineItems)
      ::operator delete(items);
    items = bigger;
    capacity = newCapacity;
  }
  void copyFrom(const InlineVector& other)
  {
    if (other.count > capacity)
      grow(other.count);
    memcpy(static_cast<void*>(items), other.items, sizeof(T) * other.count);
    count = other.count;
  }
public:
  InlineVector() = default;
  InlineVector(std::initializer_list<T> list) { append(list.begin(), list.end()); }
  InlineVector(const T* first, const T* last) { append(first, last); }
  InlineVector(const InlineVector& other) { copyFrom(other); }
  InlineVector(InlineVector&& other) noexcept
  {
    if (other.items != other.inlineItems)
    {
      items = other.items; // (the heap block changes hands)
      capacity = other.capacity;
      count = other.count;
      other.items = other.inlineItems;
      other.capacity = N;
      other.count = 0;
    }
    else
      copyFrom(other);
  }
  InlineVector& operator=(const InlineVector& other)
  {
    if (this != &other)
    {
      count = 0;
      copyFrom(other);
    }
    return *this;
  }
  InlineVector& operator=(InlineVector&& other) noexcept
  {
    if (this == &other)
      return *this;
    if (other.items != other.inlineItems)
    {
      if (items != inlineItems)
        ::operator delete(items);
      items = other.items;
      capacity = other.capacity;
      count = other.count;
      other.items = other.inlineItems;
      other.capacity = N;
      other.count = 0;
    }
    else
    {
      count = 0;
      copyFrom(other);
    }
    return *this;
  }
  ~InlineVector()
  {
    if (items != inlineItems)
      ::operator delete(items);
  }
  void push_back(const T& item)
  {
    if (count == capacity)
    {
      T copy = item; // (item may be one of ours)
      grow(count + 1);
      items[count++] = copy;
      return;
    }
    items[count++] = item;
  }
  void pop_back() { --count; }
  // [first, last), of no element of this vector, at its end.
  void append(const T* first, const T* last)
  {
    const uint32_t more = uint32_t(last - first);
    if (count + more > capacity)
      grow(count + more);
    if (more)
      memcpy(static_cast<void*>(items + count), first, sizeof(T) * more);
    count += more;
  }
  // The same before its first.
  void prepend(const T* first, const T* last)
  {
    const uint32_t more = uint32_t(last - first);
    if (count + more > capacity)
      grow(count + more);
    memmove(static_cast<void*>(items + more), items, sizeof(T) * count);
    if (more)
      memcpy(static_cast<void*>(items), first, sizeof(T) * more);
    count += more;
  }
  void prepend(T item) { prepend(&item, &item + 1); }
  // The first `wanted` elements, all of them there.
  void truncate(size_t wanted) { count = uint32_t(wanted); }
  void reserve(size_t wanted)
  {
    if (wanted > capacity)
      grow(uint32_t(wanted));
  }
  void clear() { count = 0; }
  bool operator==(const InlineVector& other) const { return std::equal(begin(), end(), other.begin(), other.end()); }
  bool empty() const { return count == 0; }
  size_t size() const { return count; }
  T* begin() { return items; }
  T* end() { return items + count; }
  const T* begin() const { return items; }
  const T* end() const { return items + count; }
  T& back() { return items[count - 1]; }
  const T& back() const { return items[count - 1]; }
  T& operator[](size_t i) { return items[i]; }
  const T& operator[](size_t i) const { return items[i]; }
private:
  T* items = inlineItems;
  uint32_t count = 0, capacity = N;
  T inlineItems[N];
};
