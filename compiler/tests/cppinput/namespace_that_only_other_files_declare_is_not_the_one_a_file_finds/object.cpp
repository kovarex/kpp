#include "keyframing.h"
#include "object.h"

namespace lib::ed::object {

int keyed(int frame)
{
  return anim::key(frame);
}

int inserted(int frame)
{
  using namespace anim;
  return insert(frame);
}

int aliased(int frame)
{
  namespace keys = anim;
  return keys::key(frame) + keys::insert(frame);
}

int keyed_after(int frame)
{
  return KEYED_AFTER(frame, anim::insert(3));
}

int inserted_and_keyed(int frame)
{
  INSERT_AND_RETURN(frame);
}

}  // namespace lib::ed::object
