#include "util.h"

namespace shader {
ParseFunction shader_parser();
}
namespace function {
ParseFunction function_parser();
}

int main()
{
  if (shader::shader_parser()(20) != 41)
    return 1;
  return function::function_parser() == nullptr ? 0 : 2;
}
