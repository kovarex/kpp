// cppinput: a class's operator!= whose definition is in another file, or a friend's at its namespace's scope, is decided
// where the definition is, by its class's path and its parameters' unqualified types: beside the == it negates term by
// term (Unreal's FGameplayAttribute) or whole (`UE::Geometry::FSceneCaptureConfig`, declared in its namespace) both go;
// with no == of its parameters, both become the == (FEntityAllocationIterator, two classes' FIterator); declared beside an
// == and neither ever defined (FSetByCallerFloat), it goes
#include "shapes.h"

using namespace Engine;

int main()
{
  Geometry::Config small, large;
  large.distance = 2;
  Attribute health, mana;
  mana.id = 1;
  Handle handle;
  int sum = 0;
  for (int value : Numbers())
    sum = sum * 10 + value;
  for (int left : Countdown())
    sum = sum * 10 + left;
  Key one(5), other(-5), third(6);
  bool different = small != large && !(small != small) && health != mana && !(health != health) && handle != mana && !(handle != health);
  bool keys = one != third && !(one != other);
  return different && keys && sum == 1234321 && NeverCompared().name == 3 ? 0 : 1;
}
