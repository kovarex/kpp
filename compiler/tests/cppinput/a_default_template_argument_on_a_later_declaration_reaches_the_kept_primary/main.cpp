#include "Delegates.h"

class FOnLoaded : public TDynamicDelegate<void(int, float)>
{
};

int main()
{
  FOnLoaded loaded;
  TDynamicDelegate<int(), FThreadSafeDelegateMode> safe;
  TTriple<char*> triple;
  THandle<int>* handle = nullptr;
  THandle<int, FDefaultTag>* same = handle;
  if (loaded.arity() != 2 || loaded.mode() != 1 || safe.arity() != 0 || safe.mode() != 2)
    return 1;
  if (triple.sizes() != int(sizeof(long) * 10 + sizeof(short)) || same != nullptr || !isDynamic(&loaded))
    return 2;
  return 0;
}
