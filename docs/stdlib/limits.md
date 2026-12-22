# Limits<T>

The properties of an arithmetic type: `Limits<T>::max()`, `Limits<T>::digits`. Defined for every
integer type (signed and unsigned, 8 to 64 bits), the character types (`char`, `signed char`,
`unsigned char`, `wchar_t`, `char16_t`, `char32_t`), `bool`, `float` and `double` (`long double`
is `double`). For any other T (an enumeration, a class) `is_specialized` is false and every value
is zero or false, and every function returns `T()`.

Constants (all `static constexpr`):

| member | integers, characters, bool | float / double |
|---|---|---|
| `is_specialized` | true | true |
| `is_signed` | whether negative values exist (`char` is signed, `wchar_t` is not, `bool` is not) | true |
| `is_integer`, `is_exact` | true | false |
| `has_infinity`, `has_quiet_NaN`, `has_signaling_NaN`, `is_iec559` | false | true |
| `is_bounded` | true | true |
| `is_modulo` | true for the unsigned types except bool (arithmetic wraps around) | false |
| `radix` | 2 | 2 |
| `digits` | bits of the value without the sign (`int`: 31, `uint64_t`: 64, `bool`: 1) | bits of the significand: 24 / 53 |
| `digits10` | decimal digits every value of that many digits survives: floor(digits * log10 2) | 6 / 15 |
| `max_digits10` | 0 | 9 / 17: digits needed to print every value distinctly |
| `min_exponent`, `max_exponent` | 0 | -125, 128 / -1021, 1024 (binary) |
| `min_exponent10`, `max_exponent10` | 0 | -37, 38 / -307, 308 |
| `round_style` | `FloatRoundStyle::round_toward_zero` | `FloatRoundStyle::round_to_nearest` |
| `has_denorm` | `FloatDenormStyle::denorm_absent` | `FloatDenormStyle::denorm_present` |
| `has_denorm_loss` | false | false |
| `traps` | whether a division by zero stops the program: true on x86-64 (bool's is false), false on ARM64, where it gives 0 | false |
| `tinyness_before` | false | whether a result is found too small before it is rounded: true on ARM64, false on x86-64 |

Functions (`static`):
- `max()`: the greatest finite value. `min()`: for integers the least value; for floating point the
  least positive normal value. `lowest()`: the least finite value (`-max()` for floating point).
- `epsilon()`: the difference between 1 and the next value (floating point; 0 for integers).
  `round_error()`: 0.5 (floating point), `denorm_min()`: the least positive subnormal value.
- `infinity()`, `quiet_NaN()`, `signaling_NaN()`: those values (floating point; 0 for integers).

All functions except the last three are `constexpr`.

`FloatRoundStyle` (std::float_round_style) says how a type rounds a result it cannot represent: `round_indeterminate`
(-1), `round_toward_zero` (0), `round_to_nearest` (1), `round_toward_infinity` (2), `round_toward_neg_infinity` (3).
`FloatDenormStyle` (std::float_denorm_style) says whether it has subnormal values: `denorm_indeterminate` (-1),
`denorm_absent` (0), `denorm_present` (1). Both are enumerations with these values, their enumerators named through
the type (`FloatRoundStyle::round_to_nearest`).

A program gives its own type limits by specializing Limits for it: `template <> struct std::Limits<Half> { ... };`,
with the members it needs, which `Limits<Half>` then reads, in templates too.

*Differences from C++*: `infinity()`, `quiet_NaN()` and `signaling_NaN()` cannot be used in
constant expressions; FloatRoundStyle's and FloatDenormStyle's enumerators are named through their type, not in std
itself (`std::round_to_nearest`).

## Endian

`Endian` (std::endian) is an enumeration of the byte orders of scalar types: `Endian::little`,
`Endian::big` and `Endian::native`, the order of the target. Every target kpp builds for is
little-endian, so `native` equals `little`; it is a constant, usable in `static_assert`.

## Numbers

`Numbers` (std::numbers) holds the mathematical constants, each as a `static constexpr f64` (the f64 nearest to it)
and as a variable template of the same name with `_v`, the constant in a floating-point type T: `Numbers::pi`,
`Numbers::pi_v<f32>`. All are usable in constant expressions.

| constant | value |
|---|---|
| `e` | e, 2.71828... |
| `log2e`, `log10e` | log2(e), log10(e) |
| `pi`, `inv_pi`, `inv_sqrtpi` | pi, 1/pi, 1/sqrt(pi) |
| `ln2`, `ln10` | ln(2), ln(10) |
| `sqrt2`, `sqrt3`, `inv_sqrt3` | sqrt(2), sqrt(3), 1/sqrt(3) |
| `egamma` | the Euler-Mascheroni constant, 0.57721... |
| `phi` | the golden ratio, (1 + sqrt(5))/2 |
