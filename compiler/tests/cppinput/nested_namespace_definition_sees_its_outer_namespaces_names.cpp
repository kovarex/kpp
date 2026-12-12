// A nested namespace definition, `namespace lib::render {`, is a block of namespace lib too, whose names its code sees,
// as C++ has it; the converter's scopes of it left lib's names out. A std::variant's alternative of lib::Object, which
// the union's alternative named Object hides there, was written `::Object *`, a global Object (Blender's
// COM_result.hh, blender::Object, whose `::Object` a global using-declaration elsewhere named).
#include <variant>

namespace lib {
struct Object {
  int id = 7;
};
}  // namespace lib

namespace lib::render {
struct Result {
  std::variant<std::monostate, int, Object *> value;
};

int Id(const Result &result)
{
  return std::holds_alternative<Object *>(result.value) ? std::get<Object *>(result.value)->id : 0;
}
}  // namespace lib::render

int main()
{
  lib::Object object;
  lib::render::Result result;
  result.value = &object;
  return lib::render::Id(result) == 7 ? 0 : 1;
}
