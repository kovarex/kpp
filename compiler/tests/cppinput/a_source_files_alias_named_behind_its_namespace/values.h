#pragma once
template<typename T, int N> struct Pair
{
  using Value = T;
  T value = 1;
  int count = N;
};
