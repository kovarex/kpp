#pragma once
// Blender's shader_tool/lexit: the lexer's tokens, in a namespace of their own
namespace lexit {
enum TokenType : unsigned char { Invalid, Word, Number, Assign };
constexpr int id = 5;
inline int kind() { return 1; }
struct Token {
  int id = 3;
};
}  // namespace lexit
