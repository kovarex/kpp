/* The enumerators that two of a library's headers' enumerations declare: SDL3's renderers' SDL_shaders_gl.h, `typedef
   enum { SHADER_INVALID = -1, SHADER_NONE, SHADER_SOLID, ..., NUM_SHADERS } GL_Shader;`, and SDL_shaders_vulkan.h,
   `typedef enum { SHADER_SOLID, SHADER_RGB, ..., NUM_SHADERS } VULKAN_Shader;`, which only each renderer's own files
   include. C declares the enumerators in each translation unit that includes the header, kpp once for the program,
   where they were declared twice. Each enumerator of such an enumeration is named after its header's directory
   (gl_SHADER_SOLID, vulkan_SHADER_SOLID; gl_SHADER_INVALID too, which only one declares) in the files that read the
   header, and in gl_render.h, which uses them without including gl_shaders.h and which only files that read it
   include; in a struct's array bound too (`int modules[NUM_SHADERS];`). */
#include "gl/gl_shaders.h"
#include "gl/gl_render.h"
#include "vulkan/vulkan_render.h"

int main(void)
{
  if (gl_render() != 12)
    return 1;
  if (vulkan_render() != 33)
    return 2;
  return NUM_SHADERS == 3 ? 0 : 3;
}
