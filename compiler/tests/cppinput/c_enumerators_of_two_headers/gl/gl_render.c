#include "gl_shaders.h"
#include "gl_render.h"

static GL_RenderData data;

int gl_render(void)
{
  for (int i = 0; i < NUM_SHADERS; ++i)
    data.programs[i] = i * 10;
  data.current = SHADER_RGB;
  return data.programs[SHADER_SOLID] + (int)data.current;
}
