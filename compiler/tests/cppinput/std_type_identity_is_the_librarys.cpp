// the library's TypeIdentity, of either spelling: a parameter of it deduces nothing (Blender's BlendWriter::write_struct
// and cycles' atomic_fetch_and_add)
#include <type_traits>

template <typename T> T addTo(T *target, std::type_identity_t<T> amount)
{
  *target = *target + amount;
  return *target;
}

template <typename T> T scaled(T value, typename std::type_identity<T>::type factor)
{
  return value * factor;
}

int main()
{
  long long big = 1;
  if (addTo(&big, 5) != 6)
    return 1;
  if (scaled(1.5, 2) != 3.0)
    return 2;
  return 0;
}
