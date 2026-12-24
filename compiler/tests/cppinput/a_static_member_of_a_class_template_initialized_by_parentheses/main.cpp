// cppinput: a static data member of a class template defined with an initializer in parentheses, `const T Filter<T>::Null(...);`
// (Unreal's RenderGraphDefinitions.h), is written `= T(...)`, its class no part of the type
#include "filter.h"
template<> const Handle Filter<Handle>::Special(7);
int main()
{
  return Filter<Handle>::NotUnique.index == 99 && Filter<Handle>::Other.index == 98 && Filter<Handle>::Special.index == 7 &&
             Table<Handle, 3>::Row<2>::first.index == 5 ? 0 : 1;
}
