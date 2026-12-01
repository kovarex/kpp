/* A macro's use at file scope that defines functions, which C pastes there: zstd's cpu.h, `C(sse3, 0)` of
   `#define C(name, bit) X(name, f1c, bit)`, X a function's definition, and SDL's `SDL_EGL_MakeCurrent_impl(X11)`. The
   parse read the name as a declaration's type ("the declaration declares nothing", "expected ';' after declaration"),
   errors the conversion went past, as it writes the macros out. A use of a macro whose own body defines the functions
   (Backend_impl) is written out before the conversion reads the file, and its function is converted as the file's own
   are, its declaration before it too (c_macros_defining_functions). */
typedef struct
{
  unsigned f1c;
} Cpu;

#define X(name, r, bit)                    \
  static int has_##name(Cpu const cpu) {   \
    return ((cpu.r) & (1U << bit)) != 0;   \
  }

#define C(name, bit) X(name, f1c, bit)
  C(sse3, 0)
  C(pclmuldq, 1)
#undef C

int X11_MakeCurrent(int context);

#define Backend_impl(BACKEND)                  \
  int BACKEND##_MakeCurrent(int context)       \
  {                                            \
    return context + 1;                        \
  }

Backend_impl(X11)

#define D(name, bit) X(name, f1c, bit);
  D(avx, 2)
#undef D

int main(void)
{
  Cpu cpu = {5};
  return has_sse3(cpu) + has_pclmuldq(cpu) + has_avx(cpu) - 2 + X11_MakeCurrent(1) - 2;
}
