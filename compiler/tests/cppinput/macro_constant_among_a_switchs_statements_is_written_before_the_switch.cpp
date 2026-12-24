// cppinput: a macro constant defined among a switch's statements and named by the cases after it is written before the
// switch, a constant in scope through the switch's body: one before the first label (libmv's brute_region_tracker.cc,
// `#define X 0xff` after `switch (remainder) {`), one between two cases (Blender's view3d_navigate_walk.cc,
// JUMP_HEIGHT_FACTOR and two more before `case WALK_MODAL_INCREASE_JUMP:`), and one in a switch in another switch's case
// (before the outer switch, named by its other cases and by the code after it too). Until 2026-12-14 each was written
// where its #define stood: before the first label a declaration that the labels jump past, an error in C++ as in kpp (and
// "not declared" in the cases while kpp's walk did not take a switch's names before its first label), and between two
// cases the earlier case's alone, as each of kpp's cases is a scope of its own: "not declared" in the next ones (23 errors
// of kpp's check of Blender's conversion). One whose name a case after its #undef names, a global of that name there,
// stays where it was: written before the switch, the constant would be the one that case reads.
namespace blender {

int LIMIT = 5;

int mask_of(int remainder)
{
  int mask = 0;
  switch (remainder) {
#define BIT 0x10
    case 1:
      mask = BIT;
      break;
    case 2:
      mask = BIT | (BIT << 1);
      break;
    default:
      mask = 0;
      break;
#undef BIT
  }
  return mask;
}

int jump_height(int event, int height)
{
  switch (event) {
    case 0: {
      height = 0;
      break;
    }

#define HEIGHT_FACTOR 2
#define HEIGHT_MAX 100

    case 1: {
      height = height * HEIGHT_FACTOR < HEIGHT_MAX ? height * HEIGHT_FACTOR : HEIGHT_MAX;
      break;
    }
    case 2: {
      height = height / HEIGHT_FACTOR;
      break;
    }

#undef HEIGHT_FACTOR
#undef HEIGHT_MAX
  }
  return height;
}

int nested(int outer, int inner)
{
  int result = 0;
  switch (outer) {
    case 1:
      switch (inner) {
#define STEP 7
        case 1:
          result = STEP;
          break;
        default:
          result = 2 * STEP;
          break;
      }
      break;
    default:
      result = STEP + 100;
      break;
  }
  return result + (STEP - 7);
}

int limited(int r)
{
  int total = 0;
  switch (r) {
    case 1:
#define LIMIT 3
      total = LIMIT;
      break;
#undef LIMIT
    case 2:
      total = LIMIT;
      break;
    default:
      total = 20;
      break;
  }
  return total;
}

}  // namespace blender

int main()
{
  bool masks = blender::mask_of(1) == 0x10 && blender::mask_of(2) == 0x30 && blender::mask_of(3) == 0;
  bool heights = blender::jump_height(1, 30) == 60 && blender::jump_height(1, 60) == 100 && blender::jump_height(2, 30) == 15;
  bool steps = blender::nested(1, 1) == 7 && blender::nested(1, 2) == 14 && blender::nested(2, 0) == 107;
  bool limits = blender::limited(1) == 3 && blender::limited(2) == 5 && blender::limited(3) == 20;
  return masks && heights && steps && limits ? 0 : 1;
}
