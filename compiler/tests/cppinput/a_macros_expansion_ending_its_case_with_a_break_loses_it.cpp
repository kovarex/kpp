// cppinput: a macro's use that is the last statement of its case, whose expansion ends with a `break;` of its own
// (Blender's node_shader_vector_transform.cc: `case SPACE_WORLD: SWITCH_SPACE_TYPE("world");`, whose expansion is a
// switch over `to` and `break;`, each of its cases a use of SWITCH_VECTOR_TYPE, a switch and `break;` again), ends the
// case with that break: it goes, with the use's `;` after an inner use's `break;` (`} break;;`), and no
// `fallthrough;` follows it. The breaks stayed, and an inner use's case got `break;; fallthrough;`, which only the
// break kept from running on into the next case. A break of a loop in the expansion stays.
enum Space { WORLD, OBJECT, CAMERA };
enum Kind { NORMAL, POINT };

static const char* name(short from, short to, short kind)
{
  if (from == to)
    return "same";

#define SWITCH_KIND(FROM, TO) \
  switch (kind) { \
    case NORMAL: \
      return "normal_" FROM "_to_" TO; \
    case POINT: \
      return "point_" FROM "_to_" TO; \
  } \
  break;

#define SWITCH_TO(FROM) \
  switch (to) { \
    case WORLD: \
      SWITCH_KIND(FROM, "world"); \
    case OBJECT: \
      SWITCH_KIND(FROM, "object"); \
    case CAMERA: \
      SWITCH_KIND(FROM, "camera"); \
  } \
  break;

  switch (from) {
    case WORLD:
      SWITCH_TO("world");
    case OBJECT:
      SWITCH_TO("object");
    case CAMERA:
      SWITCH_TO("camera");
  }
  return "none";

#undef SWITCH_TO
#undef SWITCH_KIND
}

#define FIRST_NEGATIVE(values, count, out) \
  for (int i = 0; i < count; ++i) { \
    if (values[i] < 0) { \
      out = i; \
      break; \
    } \
  } \
  break;

static int firstNegative(int mode, const int* values, int count)
{
  int found = -1;
  switch (mode) {
    case 0:
      FIRST_NEGATIVE(values, count, found);
    case 1:
      found = -2;
      break;
  }
  return found;
}

static bool same(const char* a, const char* b)
{
  while (*a && *a == *b)
    ++a, ++b;
  return *a == *b;
}

int main()
{
  const int values[] = {3, -1, -4};
  if (!same(name(WORLD, OBJECT, NORMAL), "normal_world_to_object") || !same(name(CAMERA, WORLD, POINT), "point_camera_to_world"))
    return 1;
  if (!same(name(OBJECT, CAMERA, 5), "none") || !same(name(5, CAMERA, POINT), "none") || !same(name(OBJECT, OBJECT, POINT), "same"))
    return 2;
  if (firstNegative(0, values, 3) != 1 || firstNegative(1, values, 3) != -2)
    return 3;
  return 0;
}
