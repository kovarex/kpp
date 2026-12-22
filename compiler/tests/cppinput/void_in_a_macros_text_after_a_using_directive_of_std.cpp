// cppinput: `void` in the text of a macro that the converter writes out stays the keyword where `using namespace std;`
// finds the library's names bare, though std has a trait void_t (OpenEXR's IMF_STD_ATTRIBUTE_IMP, Mantaflow's KEEP_UNUSED
// and GHOST_ASSERT in Blender)
#include <cstdio>
#include <vector>

using namespace std;

#define DEFINE_SHOW(name, type)                                                                                        \
  void show_##name(const vector<type>& values)                                                                         \
  {                                                                                                                    \
    for (type value : values)                                                                                          \
      printf("%s %d\n", #name, int(value));                                                                            \
  }

#define KEEP_UNUSED(value)                                                                                             \
  do                                                                                                                   \
  {                                                                                                                    \
    (void)value;                                                                                                       \
  } while (0)

DEFINE_SHOW(shorts, short)
DEFINE_SHOW(ints, int)

int main()
{
  const int unused = 4;
  KEEP_UNUSED(unused);
  show_shorts({1, 2});
  show_ints({3});
  return 0;
}
