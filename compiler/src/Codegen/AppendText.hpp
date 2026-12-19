// append(out, parts...): what `out += a + b + c;` appends, written in place. The chain makes a temporary string per
// `+` (its allocation, its copy into out, its free); append sums the parts' sizes once, grows out once and copies each
// part to its place. tools/codegen/append_in_place.py writes codegen's chains as these calls. Included by
// CodegenShared.hpp, in namespace codegen.
#pragma once
#include <algorithm>
#include <charconv>
#include <cstdint>
#include <string>
#include <string_view>
#include <type_traits>

namespace codegen
{
  // An integer's decimal digits, as std::to_string writes them (its argument promoted: a bool or a char is a number),
  // kept on the stack. A floating-point number is not one: std::to_string writes it with six decimals.
  struct Decimal
  {
    char digits[24];
    unsigned char size;
  };
  template<class T>
    requires std::is_integral_v<T> || std::is_enum_v<T>
  Decimal decimal(T value)
  {
    Decimal d;
    std::to_chars_result written = std::to_chars(d.digits, d.digits + sizeof(d.digits), +value);
    d.size = static_cast<unsigned char>(written.ptr - d.digits);
    return d;
  }

  namespace appendText
  {
    inline std::string_view piece(const std::string& s) { return s; }
    inline std::string_view piece(std::string_view s) { return s; }
    inline std::string_view piece(const char* s) { return s; }
    inline std::string_view piece(const char& c) { return {&c, 1}; }
    inline std::string_view piece(const Decimal& d) { return {d.digits, d.size}; }
    // Anything else is no text a chain appended: `s += a + 1` added numbers, or appended one char.
    template<class T> std::string_view piece(const T&) = delete;
  }

  template<class... Parts>
  void append(std::string& out, const Parts&... parts)
  {
    std::string_view views[] = {appendText::piece(parts)...};
    size_t added = 0;
    bool inside = false; // a part that is out's own text, which growing out would move
    uintptr_t begin = reinterpret_cast<uintptr_t>(out.data());
    for (std::string_view v : views)
    {
      added += v.size();
      inside |= reinterpret_cast<uintptr_t>(v.data()) - begin < out.capacity();
    }
    if (inside)
    {
      std::string copy;
      copy.reserve(added);
      for (std::string_view v : views)
        copy.append(v.data(), v.size());
      out.append(copy);
      return;
    }
    // Grown as appends grow it: reserve of the exact size alone would make many appends quadratic where reserve
    // allocates no more than asked (libc++).
    if (out.size() + added > out.capacity())
      out.reserve(std::max(out.size() + added, 2 * out.capacity()));
    for (std::string_view v : views)
      out.append(v.data(), v.size());
  }
  // Any other target (SharedText, whose += keeps each text as an entry) takes the parts as one string, made at its size.
  template<class Target, class... Parts>
    requires(!std::is_same_v<Target, std::string> && requires(Target& t, std::string s) { t += std::move(s); })
  void append(Target& out, const Parts&... parts)
  {
    std::string_view views[] = {appendText::piece(parts)...};
    size_t size = 0;
    for (std::string_view v : views)
      size += v.size();
    std::string text;
    text.reserve(size);
    for (std::string_view v : views)
      text.append(v.data(), v.size());
    out += std::move(text);
  }
}
