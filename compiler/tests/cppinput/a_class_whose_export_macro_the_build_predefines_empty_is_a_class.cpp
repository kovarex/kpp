// A class's export macro that the build predefines (an empty -D flag), whose own definition its file's `#ifndef`
// drops (gflags.h's `#ifndef GFLAGS_DLL_DECL` / `#define GFLAGS_DLL_DECL`, Blender's build giving -DGFLAGS_DLL_DECL=):
// a macro of specifier words, so `class FLAGS_DLL_DECL FlagRegisterer {` is read as the class it is.
#ifndef FLAGS_DLL_DECL
#  define FLAGS_DLL_DECL __attribute__((visibility("default")))
#endif

class FLAGS_DLL_DECL FlagRegisterer
{
public:
  FlagRegisterer(int value) : value(value) {}
  int twice() const { return value * 2; }

private:
  int value;
};

int main()
{
  FlagRegisterer registerer(4);
  return registerer.twice() == 8 ? 0 : 1;
}
