// Blender's path_templates.cc: its own TokenType, in an unnamed namespace of app, which no file reading ast.h declares
namespace app {
namespace {
enum class TokenType { Variable, Brace };
}  // namespace

int templates() { return int(TokenType::Brace); }
}  // namespace app
