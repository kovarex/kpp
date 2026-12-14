// A class that takes std::in_place_type_t itself, as Blender's BLI_any.hh does (`template<typename T, typename... Args>
// explicit Any(std::in_place_type_t<T> /*tag*/, Args &&...args)`, which `Any(T &&value)` calls with
// `std::in_place_type<T>`), keeps its tag: the type in its parameters, and the value in its constructions, in
// parentheses and braces, through an alias of the class and in a placement new. A variant's construction in place still
// builds its alternative, one that is a pointer by a cast of its argument.
#include <cstdio>
#include <new>
#include <utility>
#include <variant>
#include <vector>

class Box {
 public:
  template<typename T, typename... Args>
  explicit Box(std::in_place_type_t<T> /*tag*/, Args &&...args)
      : size_(int(sizeof(T))), value_(int(T(std::forward<Args>(args)...)))
  {
  }

  template<typename T>
  Box(T &&value) : Box(std::in_place_type<T>, std::forward<T>(value))
  {
    converted_ = true;
  }

  void reset_to_short(int value)
  {
    this->~Box();
    new (this) Box(std::in_place_type<short>, value);
  }

  int size_ = 0;
  int value_ = 0;
  bool converted_ = false;
};

using BoxAlias = Box;

static Box make_long(int value)
{
  return Box{std::in_place_type<long long>, value};
}

class Params {
 public:
  void add_float(float value)
  {
    values_.emplace_back(std::in_place_type<float>, value);
  }
  void add_int(int value)
  {
    values_.emplace_back(std::in_place_type<int>, value);
  }
  void add_pointer(const int &value)
  {
    values_.emplace_back(std::in_place_type<const int *>, &value);
  }
  float first_float() const
  {
    return std::get<float>(values_[0]);
  }
  int second_int() const
  {
    return std::get<int>(values_[1]);
  }
  int third_pointed() const
  {
    return *std::get<const int *>(values_[2]);
  }

 private:
  std::vector<std::variant<int, float, const int *>> values_;
};

int main()
{
  Box a(std::in_place_type<short>, 7);
  Box b(42);
  Box c = make_long(9);
  BoxAlias d(std::in_place_type<char>, 65);
  d.reset_to_short(5);
  Params params;
  params.add_float(2.5f);
  params.add_int(3);
  static const int pointed = 11;
  params.add_pointer(pointed);
  printf("%d %d %d %d %d %d %d %d %d %d %g %d %d\n",
              a.size_,
              a.value_,
              b.size_,
              b.value_,
              int(b.converted_),
              c.size_,
              c.value_,
              d.size_,
              d.value_,
              int(d.converted_),
              double(params.first_float()),
              params.second_int(),
              params.third_pointed());
  return 0;
}
