#pragma once

template<typename T> struct Slot
{
  T value;

  void put(T *pointer, int at) { value = pointer[at]; }
};
