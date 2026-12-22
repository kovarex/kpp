// A template all of whose parameters were used only as a container's allocator, which kpp's containers do not have, is no
// template any more: its `template<...>` goes with them. (OpenImageIO's span.h, `template<class Allocator> constexpr
// span(std::vector<T, Allocator>& v)`: until 2026-12-22 the header stayed with a todo, and no vector converted to a span.)
#include <vector>

template<typename T>
class View {
public:
  // The elements of a vector.
  template<class Allocator>
  View(std::vector<T, Allocator>& v) : begin_(v.data()), size_(int(v.size())) {}
  template<class Allocator> View(const std::vector<T, Allocator>& v) : begin_(v.data()), size_(-int(v.size())) {}
  int size() const { return size_; }
  const T* begin() const { return begin_; }

private:
  const T* begin_;
  int size_;
};

template<typename A>
int count(const std::vector<int, A>& v)
{
  return int(v.size());
}

template<typename T, typename A>
T first(const std::vector<T, A>& v)
{
  return v[0];
}

int sizeOf(View<int> view)
{
  return view.size();
}

int main()
{
  std::vector<int> values = {4, 5, 6};
  const std::vector<int> fixed = {7, 8};
  return sizeOf(values) == 3 && sizeOf(fixed) == -2 && count(values) == 3 && first(fixed) == 7 ? 0 : 1;
}
