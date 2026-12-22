// A std::variant that no union can be declared for is the library's std::Variant, a class of its alternatives: one whose
// alternatives name a template's parameters (Blender's List<T>, `std::variant<Span<T>, const T *> values() const`), a
// pack's, and one of a function's own class. So is one whose alternatives are an instance of a template's, as it is passed
// to that template (BLI_unique_sorted_indices.hh's `Vector<std::variant<IndexRange, Span<T>>, N> &r_segments`, called
// with a `Vector<std::variant<IndexRange, Span<int64_t>>>`). Every other one is a union of the program's still.
#include <variant>
#include <vector>

namespace geo {
struct Range { int start; int size; };
template <typename T> struct Span { const T* data; int size; };

template <typename T> struct List
{
  std::vector<T> items;
  T single;

  std::variant<Span<T>, const T*> values() const
  {
    if (!items.empty()) return Span<T>{items.data(), int(items.size())};
    return &single;
  }

  T sum() const
  {
    const std::variant<Span<T>, const T*> values = this->values();
    T total = T();
    if (const auto* span = std::get_if<Span<T>>(&values)) {
      for (int i = 0; i < span->size; ++i) total += span->data[i];
    }
    else if (const auto* one = std::get_if<const T*>(&values)) total = **one;
    return total;
  }
};

template <typename T> void split(Span<T> values, std::vector<std::variant<Range, Span<T>>>& segments)
{
  segments.push_back(Range{0, 1});
  segments.push_back(values);
}
}

int sumOf(const std::vector<std::variant<geo::Range, geo::Span<int>>>& segments)
{
  int sum = 0;
  for (const std::variant<geo::Range, geo::Span<int>>& segment : segments) {
    if (std::holds_alternative<geo::Range>(segment)) sum += 10 * std::get<geo::Range>(segment).size;
    else sum += std::get<geo::Span<int>>(segment).data[1];
  }
  return sum;
}

template <typename... Ts> struct Slot
{
  std::variant<Ts...> held;
  int index() const { return int(held.index()); }
};

int ofItsOwn(int n)
{
  struct Pair { int a; int b; };
  std::variant<Pair, int> held = Pair{n, n + 1};
  int sum = std::visit([](const auto& value) -> int { return int(sizeof(value)); }, held);
  held = 5;
  return sum + std::get<int>(held);
}

int area(const std::variant<geo::Range, int>& shape) { return std::holds_alternative<int>(shape) ? std::get<int>(shape) : 0; }

int main()
{
  geo::List<int> list;
  list.single = 7;
  int total = list.sum();
  list.items = {1, 2, 3};
  total += list.sum();
  std::vector<std::variant<geo::Range, geo::Span<int>>> segments;
  int values[3] = {4, 5, 6};
  geo::split<int>(geo::Span<int>{values, 3}, segments);
  total += sumOf(segments);
  geo::List<double> doubles;
  doubles.single = 2.5;
  total += int(2 * doubles.sum());
  Slot<geo::Range, geo::Span<int>> slot;
  slot.held = segments[1];
  total += 100 * slot.index();
  total += ofItsOwn(1) + area(3);
  return total == 7 + 6 + 10 + 5 + 5 + 100 + 8 + 5 + 3 ? 0 : 1;
}
