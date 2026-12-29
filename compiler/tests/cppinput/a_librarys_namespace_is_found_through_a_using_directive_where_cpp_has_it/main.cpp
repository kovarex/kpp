#include <filesystem>
#include <string>

std::string Up(const std::string& name);
int Steps();

namespace files = std::filesystem;
using namespace files;

#include "tools.hpp"

int main()
{
  return Up("a/b/c.txt") == "a/b" && Stem("a/b/c.txt") == "c" && !exists(path("/no/such/file")) && Steps() == 3 ? 0 : 1;
}
