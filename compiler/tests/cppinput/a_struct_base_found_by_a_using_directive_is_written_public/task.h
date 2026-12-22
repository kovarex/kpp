#pragma once
namespace ue::movie
{
  struct TaskContext
  {
    int base = 2;
    virtual int run() const { return base; }
    virtual ~TaskContext() = default;
  };
  template<typename T> struct Counted { T count = T(4); };
}
