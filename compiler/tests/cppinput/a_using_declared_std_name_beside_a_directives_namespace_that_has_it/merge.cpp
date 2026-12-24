// cppinput: a name that a using-declaration makes the library's, `using std::unordered_map;`, is the library's where a
// using-directive finds another namespace's using-declaration of it too, in a program that opens namespace std for a
// specialization. (Blender's cycles/session/merge.cpp, whose namespace ccl has `using std::unordered_map;` as
// OpenImageIO's has: every use was written `OIIO::unordered_map`, "codegen does not support the type ?::unordered_map".)
#include "keys.h"
#include "specs.h"
#include <cstdio>
#include <string>
using namespace lib;
namespace app
{
int count(const unordered_map<std::string, int>& m) { return int(m.size()); }
int all()
{
  unordered_map<std::string, int> m;
  m["a"] = 1;
  unordered_map<Key, int> keys;
  keys[Key{4}] = 2;
  return count(m) * 100 + Spec().width * 10 + int(keys.size());
}
}
int main()
{
  printf("%d\n", app::all());
  return 0;
}
