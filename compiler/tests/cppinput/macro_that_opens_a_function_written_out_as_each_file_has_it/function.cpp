#include "util.h"

namespace function {

NODE_PARSER_BEGIN
#ifdef WITH_PARSER
{
  return value_;
}
#endif
NODE_PARSER_END

ParseFunction function_parser()
{
  return node_parse;
}

}  // namespace function
