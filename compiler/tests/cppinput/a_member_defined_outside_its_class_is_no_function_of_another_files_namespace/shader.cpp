// The members of a class that a using-directive of this file finds, defined outside it: Blender's gpu_shader.cc defines
// blender::gpu::Shader's in namespace blender, as `Shader::Shader(const char *name)`, after `using namespace
// blender::gpu;`. Another file's directives (light_cache.cpp's `using namespace lib::eevee;`, and light_probe.h's `using
// namespace draw;` in it) make `Shader` name draw_shader.cpp's namespace too, which this file's code does not see. Until
// 2026-12-22 the conversion took `Shader::Shader` for a function of that namespace, and its last part for a name that
// namespace lib declares, so that no `Shader` of the file was written `gpu::Shader`: "'Shader' is not declared".
#include "shapes.h"

namespace lib {
using namespace lib::gpu;

static int made = 0;

Shader::Shader(int k) : kind(k)
{
  ++made;
}

int Shader::twice() const
{
  return 2 * kind;
}

static Shader *one()
{
  static Shader shader(5);
  Shader *result = &shader;
  return result;
}
}

int main()
{
  return lib::one()->twice() == 10 && lib::made == 1 && lib::baked() == 7 && lib::cached() == 4 ? 0 : 1;
}
