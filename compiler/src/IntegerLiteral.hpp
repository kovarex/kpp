#pragma once
#include <cstdint>
#include <optional>
#include <string_view>

// The value of an integer literal before any type is known (the parser's conditions of config constants, a `config` declaration's
// default): decimal, `0x`, `0b` and octal digits, `'` between them, an integer suffix or none. Nothing for a floating literal, nor
// for a value past 64 bits. (Not strtoull with base 0, which reads `0b11` as 0 in Windows' library.)
inline std::optional<uint64_t> integerLiteralValue(std::string_view spelling)
{
  while (spelling.size() > 1 && std::string_view("uUlLzZ").find(spelling.back()) != std::string_view::npos)
    spelling.remove_suffix(1);
  uint64_t base = 10;
  if (spelling.size() > 1 && spelling[0] == '0')
  {
    base = spelling[1] == 'x' || spelling[1] == 'X' ? 16 : spelling[1] == 'b' || spelling[1] == 'B' ? 2 : 8;
    spelling.remove_prefix(base == 8 ? 1 : 2);
  }
  if (spelling.empty())
    return std::nullopt;
  uint64_t value = 0;
  for (char c : spelling)
  {
    if (c == '\'')
      continue;
    const uint64_t digit = c >= '0' && c <= '9'   ? uint64_t(c - '0')
                           : c >= 'a' && c <= 'f' ? uint64_t(c - 'a' + 10)
                           : c >= 'A' && c <= 'F' ? uint64_t(c - 'A' + 10)
                                                  : UINT64_MAX;
    if (digit >= base || value > (UINT64_MAX - digit) / base)
      return std::nullopt;
    value = value * base + digit;
  }
  return value;
}
