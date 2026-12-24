#pragma once

template <typename T, typename U>
class Box;

template <typename T, typename U>
class Box<T*, U>
{
public:
  U size() const { return U(sizeof(U)); }
};
