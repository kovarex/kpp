// cppinput: the names of a using-directive in a namespace's block, in functions and classes of the namespace defined after the block and outside it
#include "other.h"
namespace service
{
  struct Sample { int x = 3; };
  static int index(int v) { return v + 1; }
}
namespace client
{
  using namespace service;
  static int run(int v, const service::Sample& s);
  struct Box;
  struct Shelf { int find(int v) const; static int count; };
}
static int client::run(int v, const service::Sample& s)
{
  const Sample& t = s;
  return index(v) + t.x;
}
struct client::Box
{
  Sample s;
  int at(int v) const { return index(v) * 10 + s.x; }
};
int client::Shelf::find(int v) const { return index(v) * 100; }
int client::Shelf::count = index(6);
int main()
{
  service::Sample s;
  if (client::run(1, s) != 5)
    return 1;
  if (client::Box().at(1) != 23)
    return 2;
  if (client::Shelf().find(2) != 300)
    return 3;
  if (client::Shelf::count != 7)
    return 4;
  return other() == 501 ? 0 : 5;
}
