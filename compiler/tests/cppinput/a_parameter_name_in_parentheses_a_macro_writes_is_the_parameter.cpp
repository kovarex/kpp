// The hint overloads abseil's btree_container.h writes by a macro, `try_emplace(const_iterator(hint) , key_arg<K> const & k,
// Args&&... args)`: the parameter's name in parentheses is the parameter hint, as C++ reads it where hint names no type,
// and each call takes the overload C++ takes (with and without a hint, a transparent key or not).
#include <cstdio>
#include <type_traits>
#include <utility>

#define MAP_COMMA ,
template <bool Transparent> struct KeyArg { template <class K, class Key> using type = Key; };
template <> struct KeyArg<true> { template <class K, class Key> using type = K; };

template <class Key, bool Transparent>
class Map {
 public:
  using key_type = Key;
  struct const_iterator { int at = 0; };
  template <class K> using key_arg = typename KeyArg<Transparent>::template type<K, key_type>;
#define MAP_MEMBER(Func, Callee, KQual, ...)                                         \
  template <class K = key_type, class... Args,                                      \
            std::enable_if_t<!std::is_convertible<K, const_iterator>::value, int> = 0> \
  decltype(auto) Func(__VA_ARGS__ key_arg<K> KQual k, Args &&...args) {             \
    return Callee(__VA_ARGS__ std::forward<decltype(k)>(k), std::forward<Args>(args)...); \
  }                                                                                 \
  friend struct std::enable_if<false> /* just to force a semicolon */
  MAP_MEMBER(try_emplace, try_emplace_impl, const &);
  MAP_MEMBER(try_emplace, try_emplace_impl, &&);
  MAP_MEMBER(try_emplace, try_emplace_hint_impl, const &, const_iterator(hint) MAP_COMMA);
  MAP_MEMBER(try_emplace, try_emplace_hint_impl, &&, const_iterator(hint) MAP_COMMA);
#undef MAP_MEMBER

 private:
  template <class K, class... Args>
  int try_emplace_impl(K &&k, Args &&...args) {
    (void)k;
    ((void)args, ...);
    return 10 * int(sizeof...(Args)) + (std::is_const<std::remove_reference_t<K>>::value ? 1 : 2);
  }
  template <class K, class... Args>
  int try_emplace_hint_impl(const_iterator hint, K &&k, Args &&...args) {
    (void)k;
    ((void)args, ...);
    return 1000 * (hint.at + 1) + 10 * int(sizeof...(Args)) + (std::is_const<std::remove_reference_t<K>>::value ? 1 : 2);
  }
};

int main() {
  Map<int, false> plain;
  Map<long, true> transparent;
  Map<int, false>::const_iterator at{4};
  Map<long, true>::const_iterator tat{7};
  const int key = 3;
  int results[] = {
      plain.try_emplace(key),          plain.try_emplace(3),         plain.try_emplace(key, 1, 2),
      plain.try_emplace(at, key),      plain.try_emplace(at, 3, 9),  plain.try_emplace(at, key, 1, 2),
      transparent.try_emplace(key),    transparent.try_emplace(3L),  transparent.try_emplace(tat, key),
      transparent.try_emplace(tat, 3L, 1),
  };
  // (clang: 1 2 21 5001 5012 5021 1 2 8001 8012)
  const int expected[] = {1, 2, 21, 5001, 5012, 5021, 1, 2, 8001, 8012};
  for (int i = 0; i < 10; ++i)
    if (results[i] != expected[i])
      return 1;
  return 0;
}
