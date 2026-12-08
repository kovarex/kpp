#include "anim_intern.h"
#include "object.h"

int main()
{
  int keyed = lib::ed::object::keyed(1);
  int inserted = lib::ed::object::inserted(3);
  int aliased = lib::ed::object::aliased(4);
  int posed = lib::ed::anim::pose(5);
  return keyed == 2 && inserted == 6 && aliased == 13 && posed == 1006 ? 0 : 1;
}
