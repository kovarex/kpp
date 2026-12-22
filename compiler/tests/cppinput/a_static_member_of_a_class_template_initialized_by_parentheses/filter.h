#pragma once
template<typename T> struct Limits { static constexpr T Max() { return T(100); } };
struct Handle
{
  using IndexType = short;
  explicit constexpr Handle(int index) : index(index) {}
  int index;
};
template<typename HandleType>
struct Filter
{
  static const HandleType NotUnique;
  static const HandleType Other;
  static const HandleType Special;
};
template <typename HandleType>
const HandleType Filter<HandleType>::NotUnique(Limits<typename HandleType::IndexType>::Max() - 1);
template <typename HandleType>
const HandleType Filter<HandleType>::Other{Limits<typename HandleType::IndexType>::Max() - 2};
template<typename T, int N>
struct Table
{
  template<int M> struct Row { static const T first; };
};
template<typename T, int N>
template<int M>
const T Table<T, N>::Row<M>::first(N + M);
