// cppinput: std::char_traits converts to the library's std::CharTraits, as Blender's BLI_string_ref.hh measures a literal
// by std::char_traits<char>::length in StringRef's constexpr constructors, where it kept its name and was undeclared (and
// 282 of StringRef's constants, `constexpr StringRefNull node_idname = "...";`, were no constants in kpp's check of
// Blender's conversion); a namespace's own char_traits that derives from it (nlohmann json's) keeps its name
#include <cstdint>
#include <string>

namespace detail {
template<typename T> struct char_traits : std::char_traits<T> {};

template<> struct char_traits<unsigned char> : std::char_traits<char> {
  using char_type = unsigned char;
  using int_type = uint64_t;

  static int_type to_int_type(char_type c) noexcept { return static_cast<int_type>(c); }
  static constexpr int_type eof() noexcept { return static_cast<int_type>(std::char_traits<char>::eof()); }
};
}  // namespace detail

class StringRef {
  const char *data_;
  int64_t size_;

 public:
  constexpr StringRef(const char *str) : data_(str), size_(str ? int64_t(std::char_traits<char>::length(str)) : 0) {}
  constexpr int64_t size() const { return size_; }
  constexpr const char *data() const { return data_; }
};

constexpr StringRef node_idname = "GeometryNodeSimulationOutput";
static_assert(node_idname.size() == 28);

int main()
{
  const char *found = std::char_traits<char>::find(node_idname.data(), 8, 'r');
  std::char_traits<char>::int_type end = std::char_traits<char>::eof();
  bool ok = found == node_idname.data() + 6 && end == -1 && std::char_traits<char>::to_int_type('\xff') == 255 &&
            detail::char_traits<char>::length("abc") == 3 && detail::char_traits<unsigned char>::eof() == UINT64_MAX &&
            detail::char_traits<unsigned char>::to_int_type((unsigned char)200) == 200;
  return ok ? 0 : 1;
}
