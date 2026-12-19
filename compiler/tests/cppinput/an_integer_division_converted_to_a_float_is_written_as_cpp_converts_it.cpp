// An integer division whose quotient C++ converts to a floating type: Blender's versioning_290.cc `float s_x =
// scene->r.xsch / image_size_x;`, which C++ divides as integers and then converts. kpp refuses an integer division
// converted to a floating type ("it truncates first"), so the conversion writes the conversion C++ makes, `float(a /
// b)`, where the walk of the C++ finds one: an initialization, an assignment, a return, a function's argument and a
// constructor's; an argument of C's math functions, which a conversion without the library does not know (Blender's
// image_gen.cc `floorf(y / checker_size)`: float for an `f` one, else double). Also where the walk does not know the division's type, a macro's name in it (`UI_UNIT_Y * 1 / 3`),
// and a macro's name alone whose text is a division by an integer (`NODE_DYS`): written as the conversion to the type
// C++ converts the value to anyway, which changes nothing whatever its type. A division of constants that divides
// exactly truncates nothing and is left as it is, and so is a template's, whose types are its arguments', a floating
// division and one that is part of a sum.
#include <cmath>
#include "interface.h"

UserDef U{20, 1.5f};

struct Render
{
  int xsch;
};

struct Scene
{
  Render r;
};

class Size
{
public:
  Size(float width, double height) : width(width), height(height) {}

  float width;
  double height;
};

class Layout
{
public:
  void unitsSet(float units) { this->units = units; }
  void offsetSet(int base) { offset[1] = (base - 1001) / 10; }

  float units = 0;
  float offset[2] = {0, 0};
};

static float twice(float x)
{
  return x * 2;
}

static double ratio(int a, int b)
{
  return a / b;
}

static float emptyMargin()
{
  return NODE_DYS;
}

static int textureWidth()
{
  return 7;
}

template<typename T> T half(T v)
{
  return v / 2;
}

int main()
{
  Scene scene{{7}};
  Scene* s = &scene;
  int size = 2;
  float s_x = s->r.xsch / size;
  double exact = 16 / 2;
  float f = 0;
  f = (s->r.xsch / 2);
  Size b(s->r.xsch / 2, 7 / 2);
  float h = 0.125f * floorf(s->r.xsch / size);
  const float aspect = textureWidth() / size;
  const float margin = UI_UNIT_Y * 1 / 3;
  const float header = NODE_DYS;
  const float scaled = UI_SCALE_FAC * 3 / 2;
  float sum = s->r.xsch / 2 + 0.5f;
  Layout layout;
  layout.unitsSet(s->r.xsch / UI_UNIT_Y);
  layout.offsetSet(1023);
  if (s_x != 3 || exact != 8 || f != 3 || b.width != 3 || b.height != 3 || h != 0.375f || aspect != 3)
    return 1;
  if (margin != 6 || header != 10 || emptyMargin() != 10 || scaled != 2.25f || sum != 3.5f)
    return 2;
  if (layout.units != 0 || layout.offset[1] != 2)
    return 3;
  if (ratio(7, 2) != 3 || twice(7 / 2) != 6 || half(7) != 3 || half(7.0) != 3.5)
    return 4;
  return 0;
}
