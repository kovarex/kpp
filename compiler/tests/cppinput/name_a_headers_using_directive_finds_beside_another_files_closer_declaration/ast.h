#pragma once
#include "lexer.h"

// Blender's shader_tool/ast.hh: the parser's namespace finds the lexer's names
namespace app::parser {
using namespace lexit;

inline TokenType assign() { return Assign; }
}  // namespace app::parser
