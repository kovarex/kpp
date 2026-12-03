/* For interop/c_names_that_are_cpp_keywords.kpp: a struct whose members C names with C++'s keywords, as Xlib's
   Visual and XVisualInfo name their visual's class (`int class;`, and `int c_class;` for a C++ compiler only), its
   XColormapEvent `int new;` and libdrm's drm_buf_map `void *virtual;`. */
typedef struct
{
  int depth;
  int class;
  int new;
  void *virtual;
  unsigned long mask;
} Visual;

int describe(const Visual *visual);
