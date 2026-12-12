namespace lib {
namespace {
struct Token {
  int kind = 2;
};
}  // namespace

int TemplateKind()
{
  Token token;
  return token.kind;
}
}  // namespace lib

namespace lib::gpu {
struct Range {
  int size = 6;
};

int RangeSize()
{
  Range range;
  return range.size;
}
}  // namespace lib::gpu

namespace lexer {
int Width()
{
  return 7;
}
}  // namespace lexer
