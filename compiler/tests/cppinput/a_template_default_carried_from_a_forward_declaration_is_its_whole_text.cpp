// A template parameter's default that a forward declaration gives, which the conversion removes, is carried to the
// definition whole, from after its `=`: its expression's first token is not where the default starts, a call's is its
// parenthesis and an operation's its operator. Until 2026-12-14 `int Offset = 2 + 3` was carried as `+ 3`, `int Factor
// = scale(3)` as `(3)` and a class template's `int Count = 1 + 3` as `+ 3`, silently.
namespace numbers {
constexpr int scale(int x) { return x * 2; }

template <typename T, int Offset = 2 + 3, int Factor = scale(3)>
T shifted(T value);

template <typename T, int Count = 1 + 3>
struct Buffer;
} // namespace numbers

namespace numbers {
template <typename T, int Offset, int Factor>
T shifted(T value) { return value * Factor + Offset; }

template <typename T, int Count>
struct Buffer {
  T values[Count];
  int count() const { return Count; }
};
} // namespace numbers

int main() {
  numbers::Buffer<int> buffer;
  return numbers::shifted(1) == 11 && buffer.count() == 4 ? 0 : 1;
}
