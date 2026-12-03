/* An interface header of a C library (c-headers.txt), kept as C, that the library's files include by a path from their
   own directory, which none of its include directories gives: SDL3's copy of the Khronos Vulkan headers,
   src/video/khronos/vulkan/vulkan.h, which src/video/SDL_vulkan_internal.h includes as "./khronos/vulkan/vulkan.h" and
   src/gpu/vulkan/SDL_gpu_vulkan.c as "../../video/khronos/vulkan/vulkan.h". The program imports it, and its import
   finds a header through the program's include directories only, which the includer's directory and `..` are nothing
   to: the converter imported "./khronos/vk.h" and "../video/khronos/vk.h", which none finds. It is imported by its
   path from the libraries' directory, as the game's own import names SDL3's, "SDL3/src/video/khronos/vulkan/vulkan.h"
   (its build.kpp's cInclude("libraries") finds it; this case's run, its .cinclude). */
#include "video/vulkan_internal.h"

int thing_gpu_result(void);

int main(void)
{
  return thing_vulkan_ready() && thing_gpu_result() == 1 ? 0 : 1;
}
