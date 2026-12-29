// cppinput: C++ looks a bare name in a class template up in no base that the template's arguments decide ([temp.dep] 4): `pick(item)` in `struct Box : Base<T>` is the function in the item's namespace, though Base has a pick, which only `this->pick`, the base's name or a using-declaration of the class means. Until 2026-12-30 the conversion wrote `this->pick(item)`, silently Base's. A base that no argument decides, the instance that a class derives from and the template itself around a class have their members found
#include <cstdio>

namespace shop
{
struct Item
{
  int price;
};
int pick(const Item& item)
{
  return item.price;
}
} // namespace shop

template <typename T>
struct Base
{
  int pick(const shop::Item& item) const { return 100 + item.price; }
  int count = 9;
};
struct Plain
{
  int pick(const shop::Item& item) const { return 200 + item.price; }
};

template <typename T>
struct Box : Base<T>
{
  int bare(const T& item) const { return pick(item); }
  int inLambda(const T& item) const
  {
    return [&](const auto& x) { return pick(x); }(item);
  }
  int written(const T& item) const { return this->pick(item) + this->count; }
};
template <typename T>
struct Brought : Base<T>
{
  using Base<T>::pick;
  int bare(const T& item) const { return pick(item); }
};
template <typename T>
struct OfPlain : Plain
{
  int bare(const T& item) const { return pick(item); }
};
template <typename T>
struct OfInstance : Base<int>
{
  int bare(const T& item) const { return pick(item); }
};
template <typename T>
struct Sized : Base<char[sizeof(T)]>
{
  int bare(const T& item) const { return pick(item); }
};
struct Last : Box<shop::Item>
{
  template <typename U>
  int bare(const U& item) const
  {
    return pick(item);
  }
};

template <typename T>
struct Around
{
  struct Low
  {
    int pick(const shop::Item& item) const { return 300 + item.price; }
  };
  struct High : Low
  {
    int bare(const T& item) const { return pick(item); }
  };
};
template <typename T>
struct List
{
  int pick(const shop::Item& item) const { return 400 + item.price; }
  struct Sorted;
};
template <typename T>
struct List<T>::Sorted : List<T>
{
  int bare(const T& item) const { return pick(item); }
};

template <typename T>
struct Handle;
template <typename T>
int valueOf(Handle<T>* handle)
{
  return handle->value;
}
template <typename T>
struct Counted
{
  template <typename H>
  int valueOf(H* handle)
  {
    return 500 + handle->value;
  }
};
template <typename T>
struct Handle : Counted<T>
{
  T value = 5;
  template <typename U>
  friend int valueOf(Handle<U>* handle);
  int bare() { return valueOf(this); }
};

template <typename T>
int inFunction(const T& item)
{
  struct Low
  {
    int pick(const shop::Item& of) const { return 600 + of.price; }
  };
  struct High : Low
  {
    int bare(const T& of) const { return pick(of); }
  };
  return High().bare(item);
}

int main()
{
  const shop::Item item{1};
  const Box<shop::Item> box;
  const int here[] = {box.bare(item), box.inLambda(item), Sized<shop::Item>().bare(item), Around<shop::Item>::High().bare(item), inFunction(item)};
  const int members[] = {box.written(item), Brought<shop::Item>().bare(item), OfPlain<shop::Item>().bare(item), OfInstance<shop::Item>().bare(item), Last().bare(item), List<shop::Item>::Sorted().bare(item)};
  int right = 0;
  for (int value : here)
    right += value == 1;
  const int expected[] = {110, 101, 201, 101, 101, 401};
  for (int i = 0; i < 6; ++i)
    right += members[i] == expected[i];
  right += Handle<int>().bare() == 5;
  printf("%d of 12\n", right);
  return right == 12 ? 0 : 1;
}
