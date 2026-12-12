// cppinput: a macro constant defined among the elements of a declaration's initializer (Blender's uvedit_unwrap_ops.cc
// defines `PACK_ROTATE_METHOD_AXIS_ALIGNED_OFFSET 3` among pack_rotate_method_items' items, where the ones it counts
// start) is written after the declaration, as one among an enumeration's enumerators is after the enumeration. Until
// 2026-12-12 it was written where the #define stood, in the braces, which kpp's parse refused, and the check of the
// rest of the file was lost (949 errors of kpp's check of Blender's conversion).
namespace blender {

struct EnumPropertyItem {
  int value;
  const char *identifier;
};

static const EnumPropertyItem rotate_method_items[] = {
    {0, "ANY"},
    {1, "CARDINAL"},

#define ROTATE_METHOD_AXIS_ALIGNED_OFFSET 2
    {2, "AXIS_ALIGNED"},
    {3, "AXIS_ALIGNED_X"},
    {0, nullptr},
};

const EnumPropertyItem *aligned_items()
{
  return rotate_method_items + ROTATE_METHOD_AXIS_ALIGNED_OFFSET;
}

int local_total()
{
  const int values[] = {
      1,
#define LOCAL_STEP 10
      2,
  };
  return values[0] + values[1] + LOCAL_STEP;
}

}  // namespace blender

int main()
{
  return blender::aligned_items()->value == 2 && blender::local_total() == 13 ? 0 : 1;
}
