// std::quoted, what a stream writes of a std::bitset, a std::error_code and a path, and a temporary stream before the
// operator (Blender's cryptomatte.cc and gpu_shader.cc).
#include <bitset>
#include <filesystem>
#include <iomanip>
#include <sstream>
#include <string>
#include <system_error>

namespace fs = std::filesystem;

static unsigned int hash_of(const std::string &hex_encoded)
{
  unsigned int hash = 0;
  std::istringstream(hex_encoded) >> std::hex >> hash;
  return hash;
}

int main()
{
  const fs::path file = "one.glsl";
  std::stringstream ss;
  ss << std::bitset<4>(5) << " " << std::quoted("a \"b\"") << " " << std::error_code() << " " << file;
  if (ss.str() != "0101 \"a \\\"b\\\"\" system:0 \"one.glsl\"")
    return 1;
  std::string bits, text;
  ss >> bits >> std::quoted(text);
  return bits == "0101" && text == "a \"b\"" && hash_of("ff") == 255 ? 0 : 2;
}
