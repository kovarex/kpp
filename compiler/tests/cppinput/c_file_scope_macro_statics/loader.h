/* The statics a macro's use at file scope declares, as SDL_render_vulkan.c's and SDL_gpu_vulkan.c's VULKAN_FUNCTIONS()
   of `static PFN_##name name = NULL;` each declare the Vulkan loader's vkCreateInstance: `private`, as a static the
   parse reads is written. They stayed `static`, which kpp reads as the program's name, so that the two files' were
   one name declared twice. So did the static function after such a use without a `;`, which the parse read as a
   macro before the function's type, the declaration starting at the use (each file's adjust). A static inside a
   function the expansion defines stays one, and so does a static a use inside a function declares. COUNTER's use is
   written out before the conversion reads the file (c_macros_defining_functions), so that its function is converted as
   one the file writes: named after its file, as a static function named as one of the library's is (nextOfmain). */
typedef int (*Operation)(int);

#define LOADER_FUNCTIONS() \
  LOADER_FUNCTION(scale)   \
  LOADER_FUNCTION(shift)

int loaded_scale(int x);
int other_total(void);
