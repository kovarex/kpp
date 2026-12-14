// cppinput: a global built from arguments, one after the first a macro's call, is a variable, as in C++, where the macro
// expands to an expression: Blender's text_format_pov.cc `static const Span<const char *>
// text_format_pov_literals_reserved(text_format_pov_literals_reserved_data,
// ARRAY_SIZE(text_format_pov_literals_reserved_data));`. Until 2026-12-14 the conversion's parse, which leaves the macro
// unexpanded, took the arguments for a function's parameters, the call for a parameter of the type ARRAY_SIZE, and lost
// there: "expected ')' after parameters". A function's parameter that a pointer to a function is, its name in
// parentheses (`Number (*make)(Number)`), stays one. Blender's Span has an InitializerList constructor, which braces
// would choose in kpp, so its object is written `= Span<const char *>(...)`, its type again, the pointers among its
// template's arguments too (until 2026-12-14 a type with a `*` stayed as C++ wrote it, "could not be written again").
#include <cstddef>
#include <cstdio>
#include <initializer_list>

#define ARRAY_SIZE(arr) (sizeof(arr) / sizeof(*(arr)))

template<typename T> struct Span
{
  const T *data;
  size_t size;
  Span(const T *data, size_t size) : data(data), size(size) {}
  Span(std::initializer_list<T> list) : data(list.begin()), size(list.size()) {}
};

template<typename T> struct Range
{
  const T *data;
  size_t size;
  Range(const T *data, size_t size) : data(data), size(size) {}
};

static const char *const words_data[] = {"if", "else", "while"};
static const Span<const char *> words(words_data, ARRAY_SIZE(words_data));

namespace lists
{
const int numbers_data[] = {4, 5, 6, 7};
const Range<int> numbers(numbers_data, ARRAY_SIZE(numbers_data)), first_two(numbers_data, 2);
}  // namespace lists

typedef int Number;
static Number apply(Number value, Number (*make)(Number));

static Number twice(Number value) { return 2 * value; }

static Number apply(Number value, Number (*make)(Number)) { return make(value); }

int main()
{
  int even = 0;
  for (size_t i = 0; i < lists::numbers.size; i++)
    even += lists::numbers.data[i] % 2 == 0;
  printf("%d %d %d %d %s\n", int(words.size), int(lists::numbers.size), int(lists::first_two.size), even + apply(3, twice),
         words.data[2]);
  return words.size == 3 && lists::numbers.size == 4 && lists::first_two.size == 2 && even == 2 ? 0 : 1;
}
