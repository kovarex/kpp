/* A compound literal whose braces a macro holds, as SDL_gpu_vulkan.c's `return (VkComponentMapping)IDENTITY_SWIZZLE;`
   with `#define IDENTITY_SWIZZLE { VK_COMPONENT_SWIZZLE_IDENTITY, ... }`: the parse reads a cast of a name, and the
   macro is written out at its use, so the cast's parentheses go as a compound literal's do, `Mapping{ ... }`. They
   stayed, `(Mapping){ ... }`, which kpp read as a parenthesised name before braces ("expected ';' after return"). A
   cast of a macro that is no brace list stays a cast, and the macro's braces in an initializer stay braces. */
typedef enum
{
  SWIZZLE_IDENTITY,
  SWIZZLE_ZERO,
  SWIZZLE_R
} Swizzle;

typedef struct Mapping
{
  Swizzle r, g, b, a;
} Mapping;

struct Point
{
  int x, y;
};

#define IDENTITY_SWIZZLE \
  {                      \
    SWIZZLE_IDENTITY,    \
    SWIZZLE_ZERO,        \
    SWIZZLE_R,           \
    SWIZZLE_IDENTITY     \
  }
#define ORIGIN { 3, 4 }
#define LIMIT (2 + 5)

static Mapping identity(void)
{
  return (Mapping)IDENTITY_SWIZZLE;
}

int main(void)
{
  Mapping m = identity();
  struct Point p = (struct Point)ORIGIN;
  Mapping table[2] = { IDENTITY_SWIZZLE, IDENTITY_SWIZZLE };
  long limit = (long)LIMIT;
  return m.g == SWIZZLE_ZERO && m.b == SWIZZLE_R && p.x + p.y == limit && table[1].b == SWIZZLE_R ? 0 : 1;
}
