// cppinput: a source file's using-directive in a namespace's block goes, as one outside any block does, and each name it
// finds is written qualified by the namespace it names: C++ limits the directive to its translation unit, and kpp's
// namespace is every file's. The names it finds are found at the level of the namespace around both (C++'s
// [namespace.udir] 2), before an outer namespace's of the name (shader.cpp's float3, metadata's beside blender's), in
// later blocks of the namespace too (float2_size), and another source file's directive is no part of this one's lookup
// (interface.cpp's float2, blender's, which shader.cpp's `using namespace metadata;` would have made metadata's).
// Until 2026-12-07 such a directive stayed, so every file's namespace had the names: Blender's gl_shader_interface.cc
// put shader_tool's metadata, its enumerators float2 and float3 among them, beside blenlib's float2 and float3 in all of
// namespace blender ('float3' is ambiguous, 36,464 errors of kpp's check of Blender's conversion). A name before `::` is
// found through a directive only as a namespace's or a type's (Unreal's `LowLevelTasks::FScheduler` is no
// LowLevelTasks::LowLevelTasks, the namespace's log category).
#include "math.h"
#include "metadata.h"

namespace blender
{
float sum(const float3& v)
{
  return v.x + v.y + v.z;
}
}

int main()
{
  blender::float3 v;
  v.x = 1;
  v.y = 2;
  v.z = 3;
  return blender::sum(v) == 6 && blender::vertex_size() == 24 && blender::gpu::shader::float2_size() == 8 &&
                 blender::launched_twice() == 10
             ? 0
             : 1;
}
