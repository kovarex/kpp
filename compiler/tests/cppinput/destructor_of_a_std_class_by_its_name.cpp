// cppinput: the destructor of a std class called on an object names the class as kpp does: `text->~basic_string()` and,
// after a `using std::string;`, `text->~string()` are `~String()`, as `~vector()` is `~Vector()`. Blender's test of its
// linear allocator destroys the strings that it made so.
#include <cstdio>
#include <memory>
#include <new>
#include <string>
#include <vector>

struct Loud
{
  ~Loud() { printf("gone\n"); }
};

int main()
{
  using std::string;
  alignas(string) unsigned char room[sizeof(string)];
  std::string* text = new (room) std::string("a text that is long enough for the heap to hold it");
  printf("%d\n", int(text->size()));
  text->~basic_string();
  string& second = *new (room) string("second");
  printf("%s\n", second.c_str());
  second.~string();
  alignas(std::vector<Loud>) unsigned char more[sizeof(std::vector<Loud>)];
  std::vector<Loud>* loud = new (more) std::vector<Loud>(2);
  loud->~vector();
  std::unique_ptr<Loud>* owner = new (more) std::unique_ptr<Loud>(new Loud);
  owner->~unique_ptr();
  return 0;
}
