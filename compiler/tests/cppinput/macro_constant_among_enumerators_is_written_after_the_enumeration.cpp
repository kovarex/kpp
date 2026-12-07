// cppinput: a macro constant defined among an enumeration's enumerators (Blender's DNA_space_enums.h defines
// `SPACE_TYPE_NUM (SPACE_PROJECT + 1)` after eSpace_Type's last one) is written after the enumeration, where a
// declaration may stand, and its value names the enumerators there. Until 2026-12-07 it was written where the #define
// stood, in the enumeration's braces, which kpp's parse refused, and the enumeration was lost (1,500 errors of kpp's
// check of Blender's conversion: each SPACE_ name "not declared").
namespace blender {

enum eSpace_Type : char {
  SPACE_EMPTY = 0,
  SPACE_VIEW3D = 1,
  SPACE_PROJECT = 2

#define SPACE_TYPE_NUM (SPACE_PROJECT + 1)
};

/* use for function args */
#define SPACE_TYPE_ANY -1

}  // namespace blender

int main()
{
  using namespace blender;
  int types = SPACE_TYPE_NUM;
  char view = SPACE_VIEW3D;
  return types == 3 && view == 1 && SPACE_TYPE_ANY == -1 ? 0 : 1;
}
