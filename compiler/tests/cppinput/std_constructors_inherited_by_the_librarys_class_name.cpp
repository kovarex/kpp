// The constructors of a library class that a class inherits by the library class's name, written after its template
// arguments (Freestyle's AutoPtr) or through an alias of it (Cycles' ccl::vector, and one through a typedef), are
// named as kpp's library names the class.
#include <memory>
#include <vector>

namespace ccl {
template<typename value_type, typename allocator_type = std::allocator<value_type>>
class vector : public std::vector<value_type, allocator_type> {
 public:
  using BaseClass = std::vector<value_type, allocator_type>;
  using BaseClass::vector;
};
}  // namespace ccl

namespace listed {
template<typename T, typename A = std::allocator<T>> class vector : public std::vector<T, A> {
 public:
  typedef std::vector<T, A> Base;
  using Base::vector;
};
}  // namespace listed

template<typename T> class AutoPtr : public std::unique_ptr<T> {
 public:
  using std::unique_ptr<T>::unique_ptr;
};

int main()
{
  ccl::vector<int> v(3, 7);
  listed::vector<int> l(2, 1);
  AutoPtr<int> p(new int(4));
  return v[2] + l[1] + *p == 12 ? 0 : 1;
}
