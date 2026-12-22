// cppinput: a program's specialization of std::common_type or std::tuple_element gives its `type` as the library's own classes
// do in kpp: as Type, which std::common_type_t, `std::common_type<...>::type` and a structured binding read. The common types
// of ceres' Jet ("'std::common_type' is not declared") and the tuple elements of nlohmann::json's items ("TupleElement has no
// member 'Type'"). A tuple_element's number is an i32, as the library's: one for each `std::size_t N` was for none of them.
#include <cstddef>
#include <tuple>
#include <type_traits>
#include <utility>

namespace ceres
{
template<typename T, int N> struct Jet
{
  T a = T();
};
} // namespace ceres

template<typename T, typename U, int N>
struct std::common_type<T, ceres::Jet<U, N>> {
  using type = ceres::Jet<std::common_type_t<T, U>, N>;
};

template<typename T, int N, typename U>
struct std::common_type<ceres::Jet<T, N>, U> {
  using type = ceres::Jet<typename std::common_type<T, U>::type, N>;
};

template<typename T, typename U, int N>
struct std::common_type<ceres::Jet<T, N>, ceres::Jet<U, N>> {
  using type = ceres::Jet<std::common_type_t<T, U>, N>;
};

struct Meters
{
  int type = 1; // (a member of the name)
};
struct Feet
{
};
template<> struct std::common_type<Meters, Feet>
{
  typedef Meters type;
};

namespace nlohmann
{
template<typename It> struct Item
{
  It it;
};
template<std::size_t N, typename It, std::enable_if_t<N == 0, int> = 0> int get(const Item<It> &i) { return int(*i.it); }
template<std::size_t N, typename It, std::enable_if_t<N == 1, int> = 0> It get(const Item<It> &i) { return i.it; }
} // namespace nlohmann

namespace std
{
template<typename It>
class tuple_size<::nlohmann::Item<It>> : public std::integral_constant<std::size_t, 2>
{
};

template<std::size_t N, typename It>
class tuple_element<N, ::nlohmann::Item<It>>
{
public:
  using type = decltype(
                   get<N>(std::declval <
                          ::nlohmann::Item<It >> ()));
};
} // namespace std

struct Point
{
  int x = 1;
  int y = 2;
};
template<size_t N> int get(const Point &p) { return N == 0 ? p.x : p.y; }
template<> struct std::tuple_size<Point> : std::integral_constant<size_t, 2>
{
};
template<size_t N> struct std::tuple_element<N, Point>
{
  typedef int type;
};

// The comparison is for types whose common type is a Jet.
template<typename T, typename U> struct IsJet : std::false_type
{
};
template<typename T, int N> struct IsJet<ceres::Jet<T, N>, void> : std::true_type
{
};
template<typename T, typename U, std::enable_if_t<IsJet<std::common_type_t<T, U>, void>::value, int> = 0> int compared(const T &, const U &) { return 1; }
template<typename T, typename U, std::enable_if_t<!IsJet<typename std::common_type<T, U>::type, void>::value, int> = 0> int compared(const T &, const U &)
{
  return 2;
}

int main()
{
  static_assert(std::is_same_v<std::common_type_t<float, ceres::Jet<double, 3>>, ceres::Jet<double, 3>>);
  static_assert(std::is_same_v<std::common_type_t<const ceres::Jet<float, 3> &, const ceres::Jet<double, 3> &>, ceres::Jet<double, 3>>);
  static_assert(std::is_same_v<std::common_type_t<Meters &, const Feet>, Meters>);
  static_assert(std::is_same_v<std::common_type_t<short, long, int>, long>);
  static_assert(std::is_same_v<std::tuple_element_t<1, nlohmann::Item<const char *>>, const char *>);
  const char text[] = "A";
  auto [code, at] = nlohmann::Item<const char *>{text};
  auto [x, y] = Point();
  const bool jets = compared(ceres::Jet<double, 2>(), 1.0f) == 1 && compared(2, 1.0f) == 2;
  return jets && x + y == 3 && code == 65 && at == text && Meters().type == 1 ? 0 : 1;
}
