/* The Khronos EGL headers as SDL3's SDL_egl.h has them: one file of sections, each guarded by a name of its own
   (__eglplatform_h_), the file itself without a guard, so C reads it again at each #include and skips each section
   it read before. A section's native type depends on what was included before it: gbm.h's __GBM__ gives KMS/DRM's
   (DEVICE_TYPES here). */
#ifndef PLAT_SECTION
#define PLAT_SECTION

#if defined(DEVICE_TYPES)
typedef long native_handle;
#else
typedef int native_handle;
#endif

#endif /* PLAT_SECTION */

native_handle plat_default(void);
