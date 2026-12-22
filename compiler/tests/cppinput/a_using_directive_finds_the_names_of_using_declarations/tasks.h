#pragma once
namespace low
{
  enum class Priority { High = 3, Low = 1 };
  struct Task { int size = 6; };
  inline int pick(long value) { return int(value) + 10; }
  inline int cost(Task task) { return task.size; }
}
namespace lib
{
  namespace tasks
  {
    using low::Priority;
    using low::pick;
    using low::Task;
    inline int launch(Priority priority) { return int(priority) * 100; }
  }
}
inline int pick(long value) { return int(value) + 20; }
