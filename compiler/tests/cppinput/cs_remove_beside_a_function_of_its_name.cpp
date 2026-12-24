// cppinput: `std::remove(path)` of one argument is C's of <cstdio>, written `::remove` where a nearer function of the name stands (it was written `remove(path)` there too, which called the function around it without an end, silently), and so is a bare `remove(path)` after `using std::remove;` (Cycles' path_remove)
#include <algorithm>
#include <cstdio>
#include <string>
namespace files
{
bool remove(const std::string& path)
{
  return std::remove(path.c_str()) == 0;
}
bool rename(const std::string& from, const std::string& to)
{
  return std::rename(from.c_str(), to.c_str()) == 0;
}
bool gone(const std::string& path)
{
  using std::remove;
  return remove(path.c_str()) != 0;
}
} // namespace files
struct File
{
  std::string path;
  bool remove() const { return std::remove(path.c_str()) == 0; }
};
bool removed(const char* path)
{
  return std::remove(path) == 0;
}
int main()
{
  const char* none = "no_such_file_of_this_test";
  const File file{none};
  printf("%d %d %d\n", int(files::remove(none)), int(files::rename(none, none)), int(files::gone(none)));
  printf("%d %d\n", int(file.remove()), int(removed(none)));
  int numbers[] = {1, 2, 1, 3};
  const int left = int(std::remove(numbers, numbers + 4, 1) - numbers);
  printf("%d %d %d\n", left, numbers[0], numbers[1]);
  return 0;
}
