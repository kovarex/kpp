#include "util.h"

namespace shader {

NODE_PARSER_BEGIN
#ifdef WITH_PARSER
{
  Item twice = value_ * 2;
  return twice;
}
#endif
NODE_PARSER_END

ParseFunction shader_parser()
{
  return node_parse;
}

}  // namespace shader
