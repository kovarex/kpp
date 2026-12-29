// cppinput: an argument that a format's 64-bit conversion (%zu, %lld) reads is written size_t(...) or int64_t(...), a container's size being an int in kpp, but a literal that is no integer: a text, a floating number and nullptr stay what they are, which a check of the arguments' types asks (Unreal's checks of its format strings)
#include <cstddef>
#include <type_traits>

#define NAME "name"

template<typename... Arguments>
constexpr int integers(const char*, Arguments...)
{
  return (0 + ... + int(std::is_integral_v<Arguments>));
}

template<typename Argument>
constexpr bool isText(const char*, Argument)
{
  return std::is_same_v<Argument, const char*>;
}

static_assert(integers("%zu", "text") == 0);
static_assert(integers("%lld %zu", 43.0f, -1.5e3) == 0);
static_assert(integers("%zu and %zu", nullptr, NAME) == 0);
static_assert(isText("%zu", "two " "texts"));

int main()
{
  int count = 3;
  int changed = integers("%zu", "text") + integers("%llu", 0x1p3) + integers("%zd", NAME " and more");
  return changed + integers("%zu %lld %d", count, 5, -2) - 3;
}
