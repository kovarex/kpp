#include "solver.h"
namespace app
{
int widthOf(struct Handle *handle) { return handle->number; }
int second()
{
  Handle handle;
  return limitOf(AxisY) * 100 + Limits().most * 10 + widthOf(&handle);
}
}
