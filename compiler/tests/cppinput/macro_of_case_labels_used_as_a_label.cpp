// A macro whose text is case labels, used as a label (Blender's `IDP_ANY_STRUCT_TYPE_CASE: {`): its labels, written out
// at the use, one label listing their values, as the switch's own labels side by side are. Until 2026-12-19 the macro
// was left with a TODO and its use was a label of its name that no case jumps to: its values went to the switch's
// default, silently, or, with none, did nothing.
#include "macro_of_case_labels_used_as_a_label.h"

// No default: each value a case of its own.
int size(PropertyType type)
{
  int result = 0;
  switch (type) {
    case PROPERTY_STRING:
      result = 1;
      break;
    ANY_STRUCT_PROPERTY_CASE: {
      result = 8;
      break;
    }
    case PROPERTY_INT:
    case PROPERTY_FLOAT:
      result = 4;
      break;
  }
  return result;
}

// Labels side by side before the macro's, and a default after it: the structs are not the default's.
const char* kind(PropertyType type)
{
  switch (type) {
    case PROPERTY_STRING:
    case PROPERTY_INT:
    ANY_STRUCT_PROPERTY_CASE:
      return "named";
    default:
      return "other";
  }
}

// The macro's labels first, and a label right after them that shares their statements.
int weight(PropertyType type)
{
  switch (type) {
    ANY_STRUCT_PROPERTY_CASE:
    case PROPERTY_FLOAT:
      return 2;
    default:
      return 1;
  }
}

// An enum class's values, qualified.
bool round(Shape shape)
{
  switch (shape) {
    ROUND_SHAPE_CASE:
      return true;
    default:
      return false;
  }
}

int main()
{
  if (size(PROPERTY_STRING) != 1 || size(PROPERTY_CURVE) != 8 || size(PROPERTY_BAND) != 8 || size(PROPERTY_PROFILE) != 8 ||
      size(PROPERTY_FLOAT) != 4)
    return 1;
  if (kind(PROPERTY_BAND)[0] != 'n' || kind(PROPERTY_INT)[0] != 'n' || kind(PROPERTY_FLOAT)[0] != 'o')
    return 2;
  if (weight(PROPERTY_CURVE) != 2 || weight(PROPERTY_PROFILE) != 2 || weight(PROPERTY_FLOAT) != 2 || weight(PROPERTY_INT) != 1)
    return 3;
  if (!round(Shape::Moon) || !round(Shape::Circle) || round(Shape::Star))
    return 4;
  return 0;
}
