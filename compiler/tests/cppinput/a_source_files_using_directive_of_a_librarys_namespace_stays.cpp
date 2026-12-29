// cppinput: a source file's using-directive of a namespace of the library stays, private to the file, also where it names the
// namespace by a name that the program gives it (`namespace fs = std::filesystem;`): the conversion does not know what is in
// such a namespace, so that it cannot write the names that the directive finds with it, as it does for one of the program's.
// So does one in an unnamed namespace, whose braces go. Until 2026-12-29 one by the program's name went, and the names that
// it finds were not declared; one that names std::filesystem itself stayed, for every file.
#include <filesystem>
#include <string>

namespace fs = std::filesystem;
namespace files = fs;
using namespace fs;

bool There(const char* name)
{
  return exists(path(name));
}

namespace
{
using namespace files;

int Length(const path& p)
{
  return int(p.string().size());
}
}

namespace own
{
using namespace ::fs;
using path = path;

struct Named : public path
{
  using path::path;
  int Parts() const
  {
    int count = 0;
    for (auto it = begin(); it != end(); ++it)
      ++count;
    return count;
  }
};
}

namespace shop
{
using namespace std::filesystem;

std::string Leaf(const path& p)
{
  return p.filename().string();
}
}

int main()
{
  own::Named named("a/b/c.txt");
  bool right = named.Parts() == 3 && Length(named) == 9 && shop::Leaf(named) == "c.txt" && !There("/no/such/file");
  return right ? 0 : 1;
}
