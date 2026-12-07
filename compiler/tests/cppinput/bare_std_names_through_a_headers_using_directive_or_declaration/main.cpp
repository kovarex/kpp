// cppinput: a header's `using std::string;` in a namespace (Cycles' util/string.h, in namespace ccl) and a header's
// `using namespace std;` (Freestyle's headers, at file scope) bring the library's names into the files that include the
// header, directly or not: each bare use there, in that namespace (ccl's functions in label.cpp, whose label.h includes
// strings.h) or anywhere (main.cpp's `string text`), is converted as if `std::` were written before it, as are the uses
// in the header's own later blocks of the namespace (strings.cpp's `twice`, one file with strings.h in kpp). Until
// 2026-12-07 a header's using-declaration reached the end of its block only and a directive nothing (Blender's check:
// 609 `string` and 206 `make_unique` "not declared" in Cycles, 2,700 more in Freestyle, Mantaflow and shader_tool).
#include "label.h"
#include "node.h"

namespace Freestyle
{
int count(const Node& node) { return int(node.children.size()) + int(node.name().size()); }
}

int main()
{
  Freestyle::Node root("ab");
  Freestyle::Node leaf("c");
  root.children.push_back(&leaf);
  string text = *ccl::label(4);
  return text == "44" && Freestyle::count(root) == 3 ? 0 : 1;
}
