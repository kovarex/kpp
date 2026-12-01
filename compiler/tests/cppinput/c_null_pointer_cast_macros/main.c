/* C's null pointer as a cast of 0 to void*, by a name: vulkan_core.h's `#define VK_NULL_HANDLE ((void*)0)`, which
   SDL3's Vulkan code gives its handles, pointers to structs the library never defines (`VkSwapchainKHR` is a
   `struct VkSwapchainKHR_T *`): `rendererData->swapchain = VK_NULL_HANDLE;`, `return VK_NULL_HANDLE;`,
   `VkPipeline pipeline = VK_NULL_HANDLE;`. A use is nullptr, which kpp converts to any pointer. It was the expansion,
   a void* that kpp does not convert to the handle's type without a cast ("a pointer (void*) does not convert to
   thing_T* without a cast"), inside another macro's expansion too (SDL3's VULKAN_GLOBAL_FUNCTION). */
#include <stddef.h>
#include "handles.h"

struct holder
{
  thing current;
  thing slots[2];
};

#define RESET(holder) (holder).slots[0] = NULL_HANDLE

static thing make(void)
{
  return NULL_HANDLE;
}

static int is_null(thing t)
{
  return t == NULL_HANDLE;
}

int main(void)
{
  struct holder h;
  h.current = NULL_HANDLE;
  h.slots[1] = NO_THING;
  RESET(h);
  thing x = NULL_HANDLE;
  thing written = (void *)0;
  return h.current == x && h.slots[1] == written && make() == x && is_null(NULL_HANDLE) && is_null(h.slots[1]) &&
         is_null(h.slots[0]) ? 0 : 1;
}
