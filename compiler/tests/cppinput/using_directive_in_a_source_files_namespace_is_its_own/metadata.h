#pragma once

// Blender's shader_tool: the GLSL types' names, float2 and float3 among them, in a namespace of its own
namespace blender::gpu::shader
{
namespace metadata
{
enum Type
{
  float2 = 2,
  float3 = 3,
};
}

int type_size(metadata::Type type);
int float2_size();
}

// Unreal's LowLevelTasks: a namespace with a variable of its own name (its log category)
namespace tasks
{
inline int tasks = 1;

inline int launched()
{
  return 5;
}
}

namespace blender
{
int vertex_size();
int launched_twice();
}
