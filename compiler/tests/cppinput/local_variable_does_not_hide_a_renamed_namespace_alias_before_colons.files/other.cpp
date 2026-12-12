namespace lib {
namespace other {
struct Entry {
  int size = 9;
};
}  // namespace other

namespace bake = other;

int Other()
{
  bake::Entry entry;
  return entry.size;
}
}  // namespace lib
