#include "math.h"
#include "metadata.h"

namespace blender
{
namespace gpu
{
namespace shader
{
using namespace metadata;

int type_size(Type type)
{
  // metadata's float3: the directive's names are found at blender::gpu::shader's level, before blender's float3
  return type == float3 ? 12 : 8;
}
}
}
}

// a later block of the namespace: the directive goes on in it
namespace blender::gpu::shader
{
int float2_size()
{
  return type_size(float2);
}
}
