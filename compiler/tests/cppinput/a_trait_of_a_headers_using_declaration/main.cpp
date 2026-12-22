// cppinput: `typename make_unsigned<T>::type` after a header's `using std::make_unsigned;` in a namespace, in another header of the namespace and qualified with it, is the library's MakeUnsigned<T>, as std::make_unsigned's is; a namespace's own trait of the name stays its own
#include "meta.h"
#include "functions.h"

int main()
{
  if (eigen::internal::range(-3, 4) != 7u || eigen::range(short(-1)) != 65535)
    return 1;
  return own::width(1) == 1 && eigen::internal::width('a') == 1 ? 0 : 2;
}
