// cppinput: a name that the file's using-directives and using-declarations find is the one C++ finds where the
// conversion writes it again or once took it for a member's: the first name of a trailing return type, after its `->`,
// a function's (`auto make() -> Thing` under `using namespace shapes;`, written `shapes::Thing`: it stayed bare, and kpp
// took other.cpp's global Thing, of 9 sides where C++ has 7) and a lambda's (Blender's shader_tool, `[&](const Member
// &m) -> string {` under `using namespace std;`); a direct-initialization's type, written again as its value's
// (Blender's AppConfig, `static const string NAME("app")` as `= string("app")`); and a macro's text after the file's own
// `using std::string;` (glog's DEFINE_CHECK_STROP_IMPL, `string* Check##func##expected##Impl(...)`). Each `string` was
// "'string' is not declared", 22 errors of kpp's check of Blender's conversion.
#include <string>
#include "thing.h"
#include "log.h"

using namespace std;

static const string NAME("app");
static const string DIR("." + NAME);

int otherSides();

namespace shapes_user
{
using namespace shapes;

auto make() -> Thing
{
  return {};
}
}

auto title() -> string
{
  return NAME + "!";
}

int main()
{
  auto shout = [](const string& s) -> string { return s + "?"; };
  string* joined = firstJoin(NAME, DIR);
  int result = 0;
  if (title() != "app!")
    result |= 1;
  if (shout(NAME) != "app?")
    result |= 2;
  if (DIR != ".app")
    result |= 4;
  if (*joined != "app.app")
    result |= 8;
  if (shapes_user::make().sides != 7)
    result |= 16;
  if (otherSides() != 9)
    result |= 32;
  delete joined;
  return result;
}
