#include "vulkan_shaders.h"
#include "vulkan_render.h"

typedef struct
{
  int modules[NUM_SHADERS];
} VULKAN_RenderData;

static VULKAN_RenderData data;

static VULKAN_Shader select_shader(int advanced)
{
  return advanced ? SHADER_ADVANCED : SHADER_SOLID;
}

int vulkan_render(void)
{
  for (int i = 0; i < NUM_SHADERS; ++i)
    data.modules[i] = i + 1;
  return data.modules[select_shader(1)] * 10 + NUM_SHADERS;
}
