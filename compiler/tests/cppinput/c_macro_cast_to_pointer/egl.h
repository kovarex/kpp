/* As Khronos's EGL/eglplatform.h and EGL/egl.h have them for C, which SDL_egl.h copies. */
#define EGL_CAST(type, value) ((type) (value))

typedef void *EGLContext;

#define EGL_NO_CONTEXT EGL_CAST(EGLContext,0)
