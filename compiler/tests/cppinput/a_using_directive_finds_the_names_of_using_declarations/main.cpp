// cppinput: a using-directive finds the names that using-declarations bring into its namespace as it finds the namespace's own
// (Unreal's TasksTest.cpp: `using namespace Tasks;` finds UE::Tasks' ETaskPriority, which is LowLevelTasks'), where they hide
// the outer namespaces' too: pick(1) in lib::tests is low::pick, never the global one
#include "tasks.h"
namespace lib
{
  namespace tests
  {
    using namespace tasks;
    int launched() { return launch(Priority::High) + int(Priority::Low); }
    int picked() { return pick(1); }
    int costs()
    {
      Task task;
      return task.size + cost(task);
    }
  }
}
int inFunction()
{
  using namespace lib::tasks;
  Task task;
  return task.size + int(Priority::High);
}
int outside() { return pick(1); }
int main()
{
  if (lib::tests::launched() != 301)
    return 1;
  if (lib::tests::picked() != 11)
    return 2;
  if (lib::tests::costs() != 12)
    return 3;
  return inFunction() == 9 && outside() == 21 ? 0 : 4;
}
