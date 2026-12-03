/* stb_image_resize's implementation as the game compiled it before its conversion, in kpp-native's header_only.c (in
   Factorio's C++, BitmapUtil.cpp): harness.cmd's C build compiles it beside the driver, with the flags of
   clib.txt's library. Its allocator is the game's, which the game's BitmapUtil defines for C (the harness's driver
   defines its own). */
#include <math.h>
#include <stddef.h>

void* kppStbirMalloc(size_t size, void* context);
void kppStbirFree(void* pointer, void* context);
#define STBIR_MALLOC(size, context) kppStbirMalloc(size, context)
#define STBIR_FREE(pointer, context) kppStbirFree(pointer, context)
#define STB_IMAGE_RESIZE_IMPLEMENTATION
#include <stb_image/stb_image_resize.h>
