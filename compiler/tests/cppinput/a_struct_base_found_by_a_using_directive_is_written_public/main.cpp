// cppinput: the access written before the base of a struct that is written as a class goes before the namespace the base's name
// is qualified with where a using-directive finds it (`class MyTask final : public ue::movie::TaskContext`)
#include "task.h"
using namespace ue::movie;
struct MyTask final : TaskContext, Counted<int>
{
  int run() const { return wasHit + base + count; }
  static int wasHit;
};
int MyTask::wasHit = 5;
int main()
{
  MyTask task;
  const TaskContext& context = task;
  return context.run() == 11 ? 0 : 1;
}
