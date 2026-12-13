#pragma once

// A macro that only the library's shaders define, as Blender's overlay_shader_shared.hh has `#define theme uniform_buf`
// under `#ifdef GPU_SHADER`: C++ reads it nowhere, so `namespace detail` stays the namespace of that name.
#ifdef FIRST_SHADER
#  define detail shader_detail
#endif
