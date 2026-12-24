// cppinput: a friend function's name is no name of its class: a bare call of it in the class, in the friend's own body too, looks
// past it (Unreal's `friend uint32 GetTypeHash(FIoFileHandle Key) { return GetTypeHash(Key.Handle); }`), so it is written with
// the namespace of the function that C++ finds where another file declares one nearer
#include "keys.h"
int main()
{
  store::Key key{20};
  if (hashOf(key) != 42)
    return 1;
  if (key.both() != 63)
    return 2;
  return mixed(key, 5) == 49 && fromOther() == 503 ? 0 : 3;
}
