// cppinput: an object-like macro of specifier words whose name is not in capitals (Cycles' `#define ccl_device static
// inline` and `#define ccl_device_inline static inline __attribute__((always_inline))`, `#define ccl_private` that is
// nothing, `#define ccl_ray_data ccl_private`) is a macro to the conversion's parse, as a name in capitals is: until
// 2026-12-07 `ccl_device int twice(int x)` was a declaration that declared nothing, and the conversion of the
// declarations after it went wrong (1,259 parse errors in Blender's conversion). Any such macro before a qualifier and
// its type, `ccl_private const Ray *ray`, is the macro, not the type (it ended the parameter's type, and the function
// lost its `static`).
#define ccl_device static inline
#define ccl_device_inline static inline __attribute__((always_inline))
#define ccl_private
#define ccl_ray_data ccl_private

struct Ray
{
  float length = 2.0f;
};

ccl_device int twice(int x)
{
  return 2 * x;
}

ccl_device_inline float scaled(ccl_private const Ray *ray, float by)
{
  return ray->length * by;
}

int main()
{
  ccl_ray_data Ray ray;
  return twice(2) == 4 && scaled(&ray, 3.0f) == 6.0f ? 0 : 1;
}
