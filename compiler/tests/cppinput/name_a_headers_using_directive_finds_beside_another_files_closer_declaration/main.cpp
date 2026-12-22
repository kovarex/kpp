// cppinput: a header's using-directive in a namespace (Blender's shader_tool ast.hh, `namespace
// blender::gpu::shader::parser { using namespace lexit; }`) stays in the conversion, and C++'s translation units that
// read the header find the lexer's names through it, at the level of the global namespace ([namespace.udir] 2). kpp,
// whose program is one, also sees the declarations of those names in a namespace around the code that only other
// translation units declare (templates.cpp's unnamed namespace of app, Blender's path_templates.cc's `enum class
// TokenType` in namespace blender; sizes.cpp's enumerators and variable of app, kinds.h's function), and finds them
// first. Where the translation unit declares none closer, the name is written qualified by the directive's namespace
// (`lexit::TokenType`, `lexit::kind()`, `lexit::Number`): in the header after the directive (ast.h's assign), in a
// header that reads it (token.h) and in a source file (user.cpp). A name the translation unit declares closer stays as
// it is written (user.cpp's Word of app::parser, the base's member id in Cursor), and so does a declaration's (Shape's
// enumerator Number). Until 2026-12-14 they all stayed bare: kpp's check refused the TokenType ones (a case label of
// lexit's beside a switch on app's TokenType, a Size returned as a TokenType), and took kind and id as app's without a
// word, first_kind() 2 and identified() 39 (Blender: 206 case labels "a lexit::TokenType, and the switch is on
// blender::TokenType", 109 "the operator == on Token and TokenType is ambiguous").
namespace app {
int templates();
int sizes();
namespace parser {
struct Cursor;
int use();
int word();
int first_kind();
int shape();
}  // namespace parser
}  // namespace app

#include "token.h"

namespace app::parser {
int identified(const Cursor &cursor);
}

int main()
{
  app::parser::Cursor cursor;
  return app::parser::use() == 12 && app::parser::word() == 7 && app::parser::first_kind() == 1 &&
                 app::parser::assign() == lexit::Assign && app::parser::identified(cursor) == 35 &&
                 app::templates() == 1 && app::sizes() == 19 && app::parser::shape() == 8
             ? 0
             : 1;
}
