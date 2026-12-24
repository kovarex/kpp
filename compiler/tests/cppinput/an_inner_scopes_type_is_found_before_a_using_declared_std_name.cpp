// cppinput: a type of the program that a namespace or a class declares is found there before the library's name that a
// using-declaration of a namespace around it brings, and such a using-declaration holds in the file's later blocks of its
// namespace too ([basic.lookup.unqual]). The program's `vector` was written `std::Vector`, silently where the code fits both,
// and a use in a later block stayed bare, "'string' is not declared".
#include <cstdio>
#include <string>
#include <vector>

namespace app
{
using std::string;
using std::vector;
namespace inner
{
struct vector
{
  int x = 1;
  int size() const { return 70; }
};
int sized()
{
  vector v;
  return v.size();
}
}
struct Holder
{
  struct vector
  {
    int size() const { return 80; }
  };
  vector mine;
  int sized() const
  {
    vector v;
    return v.size() + mine.size();
  }
};
int three()
{
  vector<int> v(3);
  return int(v.size());
}
}
namespace app
{
int six()
{
  string text = "four";
  vector<string> texts(2);
  return int(text.size() + texts.size());
}
}
int main()
{
  printf("%d %d %d %d\n", app::inner::sized(), app::Holder().sized(), app::three(), app::six());
  return 0;
}
