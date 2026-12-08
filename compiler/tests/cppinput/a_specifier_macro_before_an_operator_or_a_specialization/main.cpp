// cppinput: a macro of specifier words (each of its definitions is such words, attributes or nothing) is passed over by
// the conversion's parse wherever it stands among a declaration's specifiers, whatever follows it, and after a
// declarator's name, where an attribute stands; one that begins with an explicit specialization's `template<>` is read
// as that header; and each is written out at its uses, as the preprocessor writes them. Cycles' util/defines.h:
// `ccl_device_inline float2 operator-(const float2 &a)` was a declaration of float2 of the type ccl_device_inline, the
// parse lost at `operator`; in `ccl_device_forceinline ccl_global float *f(` the second macro was the name declared;
// `Ray ray ccl_optional_struct_init;` lost the parse at the macro; ccl_device_template_spec was left with a TODO, its
// name standing before each specialization (and passed over, the specialization would have been a function of its own,
// the template's declaration dropped as a forward one).
#include "float2.h"

int main()
{
  float2 a ccl_optional_struct_init;
  a = -(make_float2(1.0f, 2.0f) + make_zero<float2>()) * 2.0f;
  float values[2] = {3.0f, 4.0f};
  return a.x == -2.0f && a.y == -4.0f && make_zero<float>() == 0.0f && polynomial<0, 0>(a) == 0.5f &&
                 polynomial<1, 0>(a) == -4.0f && *first_of(values) == 3.0f
             ? 0
             : 1;
}
