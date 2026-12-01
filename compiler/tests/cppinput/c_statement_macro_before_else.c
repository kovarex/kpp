/* A macro of an if statement, used without `;` and followed by else, which is its if's as C pastes it: SDL_gpu_vulkan.c's
   `#define CHECK(ext) if (SDL_strcmp(name, "VK_" #ext) == 0) { supports->ext = 1; }` in `CHECK(KHR_swapchain) else
   CHECK(KHR_maintenance1) else ...`. The parse took the use for a statement of its own and the else for an expression's
   keyword ("unexpected keyword in expression"). */
#include <string.h>

typedef struct
{
  int swapchain;
  int maintenance;
  int other;
} Supports;

static void check(const char *name, Supports *supports)
{
#define CHECK(ext)                     \
  if (strcmp(name, "VK_" #ext) == 0) { \
    supports->ext = 1;                 \
  }
  CHECK(swapchain)
  else CHECK(maintenance) else supports->other = 1;
#undef CHECK
}

int main(void)
{
  Supports supports = {0, 0, 0};
  check("VK_maintenance", &supports);
  check("VK_unknown", &supports);
  return supports.swapchain == 0 && supports.maintenance == 1 && supports.other == 1 ? 0 : 1;
}
