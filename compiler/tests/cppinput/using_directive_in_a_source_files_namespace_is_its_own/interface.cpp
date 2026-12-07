#include "math.h"
#include "metadata.h"

namespace blender
{
using namespace blender::gpu::shader;
using namespace tasks;

int vertex_size()
{
  // blender's float2: shader.cpp's `using namespace metadata;` is that file's, not this one's
  float2 corner;
  corner.x = 4;
  return type_size(metadata::float3) + type_size(metadata::float2) + int(corner.x);
}
}

namespace blender
{
// the namespace before `::`, not its variable of that name, which the directive finds
int launched_twice()
{
  return tasks::launched() * 2;
}
}
