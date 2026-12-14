#pragma once
#include "ast.h"

// Blender's shader_tool/token.hh, which reads ast.h
namespace app::parser {
struct Cursor : lexit::Token {
  TokenType type() const { return Number; }
  int own_id() const { return id; }
};

inline int first_kind() { return kind(); }
}  // namespace app::parser
