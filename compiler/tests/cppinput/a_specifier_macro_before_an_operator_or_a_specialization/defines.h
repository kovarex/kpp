#pragma once

/* Qualifiers of kernel code (Cycles' util/defines.h, its branch for GCC and clang). */
#define ccl_device_inline static inline __attribute__((always_inline))
#define ccl_device_forceinline static inline __attribute__((always_inline))
#define ccl_device_template_spec template<> inline __attribute__((always_inline))
#define ccl_global
#define ccl_optional_struct_init
