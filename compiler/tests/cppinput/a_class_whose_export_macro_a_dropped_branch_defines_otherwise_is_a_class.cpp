// A class's export macro whose every definition the configuration keeps is attributes or nothing, beside one in a
// branch it drops that is more (ThorVG's thorvg.h: `#define TVG_API __global`, Sun's compiler's): the class is read
// as a class, its members converted, not a variable Paint of the type `struct LIB_API` whose body is an initializer.
#ifndef LIB_STATIC
  #if defined(__SUNPRO_C) || defined(__SUNPRO_CC)
    #define LIB_API __global
  #else
    #define LIB_API __attribute__((visibility("default")))
  #endif
#else
  #define LIB_API
#endif

struct LIB_API Paint
{
  int width = 3;
  int area() const { return width * width; }
};

int main()
{
  Paint paint;
  return paint.area() == 9 ? 0 : 1;
}
