#pragma once

using ParseFunction = int (*)(int);

#ifdef WITH_PARSER
#  include "parser.h"
#else
#  define NODE_PARSER_BEGIN ParseFunction node_parse = nullptr;
#  define NODE_PARSER_END
#endif
