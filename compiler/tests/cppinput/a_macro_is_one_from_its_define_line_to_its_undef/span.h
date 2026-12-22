#pragma once
#include <cstdio>

template<typename T> struct Span
{
  T *data;
  int size;

  void assign(T *pointer, int count)
  {
    data = pointer;
    size = count;
  }
  void fill(T value)
  {
    for (int i = 0; i < size; ++i)
      data[i] = value;
  }
};

template<typename T> T clamped(T value, T limit) { return value < limit ? value : limit; }

struct Size
{
  int value;
  explicit Size(int value) : value(value) {}
};

int limits();
