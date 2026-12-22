// cppinput: a bare `begin(x)`, `end(x)`, `get<N>(x)` or `make_error_code(x)` that finds a function of the program, in a
// namespace around the call or by its argument, stays as it is written; one that finds the library's by its argument is
// written std::, which kpp needs. All four were std::'s: nlohmann::json's `get<N>(...)` in its std::tuple_element, whose
// structured bindings had no types.
#include <array>
#include <system_error>

namespace ring
{
struct Cells
{
  int first[3] = {1, 2, 3};
};
inline int *begin(Cells &cells) { return cells.first + 1; }
inline int *end(Cells &cells) { return cells.first + 3; }
template<std::size_t N> int get(const Cells &cells) { return cells.first[N] * 10; }

enum class Fault
{
  None,
  Full
};
inline std::error_code make_error_code(Fault fault) { return std::error_code(int(fault) + 40, std::generic_category()); }

int sum(Cells &cells)
{
  int total = 0;
  for (int *at = begin(cells); at != end(cells); ++at)
    total += *at;
  return total + get<0>(cells);
}
} // namespace ring

int main()
{
  ring::Cells cells;
  const bool own = *begin(cells) == 2 && end(cells) - begin(cells) == 2 && get<2>(cells) == 30 && make_error_code(ring::Fault::Full).value() == 41;
  std::array<int, 2> pair = {6, 7};
  const bool library = get<1>(pair) == 7 && *begin(pair) == 6;
  return own && library && ring::sum(cells) == 15 ? 0 : 1;
}
