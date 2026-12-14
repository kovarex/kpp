// Blender's path_templates.cc: its own TokenType and kind, in an unnamed namespace of app, which no file reading ast.h
// declares
namespace app {
namespace {
enum class TokenType { Variable, Brace };
int kind() { return 2; }
}  // namespace

int templates() { return int(TokenType::Brace) + kind(); }
}  // namespace app
