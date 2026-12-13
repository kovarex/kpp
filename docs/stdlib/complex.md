# Complex

`Complex<T>` (std::complex) is a complex number whose two parts are of a floating-point type T, `f32` or `f64`
(`long double` is `f64`); a `Complex<T>` of any other T is an error. It is laid out as an array of two T, the real
part first: a pointer to a `Complex<T>`, or to the first of an array of them, may be read as a pointer to T.

Below, z = x + iy and w = u + iv are complex numbers, and a T operand is a real number r.

## The class

- `Complex<T>(re, im = 0)` is re + i·im, and `Complex<T>()` is 0 + i0. The constructor is implicit: a T is a
  `Complex<T>` where one is expected (`Complex<f64> z = 2.0;`).
- From a `Complex<U>` of the other floating-point type: implicit from the narrower type (a `Complex<f64>` from a
  `Complex<f32>`), explicit from the wider, whose parts are rounded (`Complex<f32>(w)`).
- `value_type` is T. `real()` and `imag()` are the parts; `real(r)` and `imag(r)` set one.
- `z = r` makes z r + i0, and `z = w` of a `Complex<U>` takes w's parts, converted to T.
- `z += r` and `z -= r` change the real part; `z *= r` and `z /= r` multiply and divide both parts. `+=`, `-=`, `*=`
  and `/=` with a `Complex<U>` of either floating-point type are the operations below of z and w converted to
  `Complex<T>`.
- `z == w` when both parts are equal; `z == r` when z is r + i0. Complex numbers have no order.
- A `Complex<T>` becomes text as `(re,im)`, each part as a T prints: `std::toString(Complex<f64>(1, -2.5))` is
  `(1,-2.5)`.
- There are no literals of imaginary numbers: `Complex<f64>(0, 2)` is C++'s `2.0i`. *Difference from C++.*

## Arithmetic

`+z` and `-z` (both parts negated), and `+`, `-`, `*` and `/` of two `Complex<T>`, of a `Complex<T>` and a T, and of
a T and a `Complex<T>`. Two operands of different types (a `Complex<f64>` and an `f32`, a `Complex<f32>` and an
integer) do not match these: convert one.

A T operand is a real number, not the complex number r + i0, so a zero part keeps its sign: z + r is (x + r) + iy,
z - r is (x - r) + iy, r - z is (r - x) - iy (the imaginary part of 1 - (1 + i0) is -0), z·r and r·z multiply both
parts by r, z / r divides both by r, and r / z is the quotient of r + i0 by z. *Difference from C++*: C++ takes r - z
as (r + i0) - z, whose imaginary part is 0 - y, +0 where y is +0.

The product z·w is (xu - yv) + i(xv + yu), each of the four products rounded on its own (none fused with an addition).
Where both of its parts come out NaN, the infinities that NaNs hid are recovered: if an operand has an infinite part,
its infinite parts become ±1 and its other parts ±0, each with its own sign, and the other operand's NaN parts ±0; if
neither has, but one of the four products overflowed, every NaN part becomes ±0; and the product is then ∞ times the
product of the numbers so made, part by part. (∞ + i∞)(1 + i0) is ∞ + i∞, where the formula gives NaN + iNaN.

The quotient z / w:
- of `Complex<f64>`, by the ratio of the smaller to the larger of |u| and |v|, so that no u² + v² is formed, with the
  operands scaled by powers of two where their parts are near the ends of f64's range: it overflows or underflows only
  where the quotient's own parts are out of f64's range or near it;
- of `Complex<f32>`, in f64, as ((xu + yv) + i(yu - xv)) / (u² + v²), whose terms cannot overflow or underflow there, and
  then rounded to f32.

Where both parts of a quotient come out NaN, infinities and zeros are recovered: a z that is not NaN + iNaN divided by
±0 ± i0 is ∞x + i∞y, the infinity of u's sign; an infinite z divided by a finite w is ∞(e + if)(u - iv), and a finite z
divided by an infinite w is 0(x + iy)(g - ih), where e and f are z's parts and g and h w's, each made ±1 where it is
infinite and ±0 where it is finite, with its sign. (1 + i1) / (0 + i0) is ∞ + i∞.

## Functions

| function | value |
|---|---|
| `real(z)`, `imag(z)` | x, y |
| `abs(z)` | the magnitude √(x² + y²), with no overflow or underflow of the squares |
| `arg(z)` | the phase angle atan2(y, x), in [-π, π] |
| `norm(z)` | x² + y², as computed (it overflows where a square does) |
| `conj(z)` | x - iy |
| `proj(z)` | z, except that an infinite z (a part infinite, the other anything, a NaN too) is +∞ + i0, the zero of y's sign |
| `polar(ρ, θ = 0)` | ρ cos θ + iρ sin θ, for a ρ ≥ 0 that is not NaN and a finite θ |
| `exp(z)` | e^x (cos y + i sin y) |
| `log(z)` | ln\|z\| + i arg z |
| `log10(z)` | log(z) / ln 10, each part |
| `sqrt(z)` | the square root whose real part is ≥ 0 |
| `pow` | below |
| `sinh(z)`, `cosh(z)`, `tanh(z)` | (e^z - e^-z) / 2, (e^z + e^-z) / 2, sinh(z) / cosh(z) |
| `asinh(z)`, `acosh(z)`, `atanh(z)` | ln(z + √(z² + 1)), ln(z + √(z + 1) √(z - 1)), (ln(1 + z) - ln(1 - z)) / 2 |
| `sin(z)`, `cos(z)`, `tan(z)` | -i sinh(iz), cosh(iz), -i tanh(iz) |
| `asin(z)`, `acos(z)`, `atan(z)` | -i asinh(iz), π/2 - asin(z), -i atanh(iz) |

The functions of a `Complex<f32>` are computed in f64 and each part of the result rounded once to f32; those of a
`Complex<f64>` in f64.

The functions with a cut take their principal value: the cut is a line of the plane across which the function jumps,
and on it, where the cut's part of z is ±0, the zero's sign says which side z is on (approached from there):

| function | cut | the value's range |
|---|---|---|
| `log`, `log10` | the negative real axis | imaginary part in [-π, π]: log(-1 + i0) is iπ, log(-1 - i0) is -iπ |
| `sqrt` | the negative real axis | real part ≥ 0: sqrt(-4 + i0) is +0 + 2i, sqrt(-4 - i0) is +0 - 2i |
| `asin`, `acos` | the real axis outside [-1, 1] | real part in [-π/2, π/2] (asin), in [0, π] (acos) |
| `atan` | the imaginary axis outside [-i, i] | real part in [-π/2, π/2] |
| `asinh` | the imaginary axis outside [-i, i] | imaginary part in [-π/2, π/2] |
| `acosh` | the real axis left of 1 | real part ≥ 0, imaginary part in [-π, π] |
| `atanh` | the real axis outside [-1, 1] | imaginary part in [-π/2, π/2] |

### pow

- `pow(z, w)` of two `Complex<T>` is exp(w log z), the product as above, computed in f64. pow(0, 0) is NaN + iNaN
  (exp(0·log 0), log 0 being -∞ + i0).
- `pow(z, r)` of a T: where z is a positive real number (y = +0 or -0, x > 0), the real power x^r + i0; otherwise the
  number of magnitude e^(r ln|z|) and phase angle r arg z.
- `pow(r, w)` of a T: where r > 0, the number of magnitude r^u and phase angle v ln r; otherwise pow(r + i0, w).
- `pow(z, n)` of an `i32` n: z multiplied by itself in `Complex<T>`, by repeated squaring, with the products above, and
  for a negative n the reciprocal 1 / z^|n| of that; `pow(z, 0)` is 1 + i0 for every z. *Difference from C++*: C++ takes
  z and n as `complex<double>` and computes exp(n log z), whose last bits differ, and whose type is
  `complex<double>` for a `complex<float>` z.
- Of two different types otherwise (a `Complex<f32>` and an f64, a T and an integer): both are taken as `Complex<f64>`,
  or as `Complex<f32>` where both are f32.

### Of a real number

`real(r)`, `imag(r)`, `arg(r)`, `norm(r)`, `conj(r)` and `proj(r)` of a number r of any arithmetic type are those of
r + i0, an integer r taken as an f64 (`real(5)` is 5.0, an f64): arg(r) is π for a negative r and for -0, and 0
otherwise; norm(r) is r²; conj(r) is r - i0; proj(r) is r + i0, +∞ + i0 for an infinite r.

## Special values

The tables give each function's value at the numbers z = x + iy with a part zero, infinite or NaN; "value" is the
function's value as defined above, on its cut where y is a zero. cis y is cos y + i sin y, and a zero's sign in a
product (+0 cis y) is the product's.

Every function's value at conj(z) is the conjugate of its value at z, the sign of a NaN y included: the tables give
y ≥ +0 and a NaN y without its sign bit. A NaN x gives the same value for either sign of the NaN where its cell does not
say otherwise. sinh, tanh, asinh and atanh are odd, f(-z) = -f(z), and cosh is even, f(-z) = f(z), where x is no NaN:
their tables give x ≥ +0 and NaN. The cells marked † are exceptions to these rules: their value is the same for every
sign of x and y.

The trigonometric functions are the hyperbolic ones of iz = -y + ix, special values included, but two cells: sin(z) is
NaN + i∞ where sinh(iz) is +∞ + iNaN (an infinite y with an infinite or NaN x), and asin(z) of an infinite x and a
NaN y is NaN + i∞, the infinity of the NaN's sign. acos has its own table.

exp:

| x \ y | +0 | finite, > 0 | +∞ | NaN |
|---|---|---|---|---|
| -∞ | +0 + i0 | +0 cis y | +0 + i0 | +0 + i0 |
| finite | e^x + i0 | value | NaN + iNaN | NaN + iNaN |
| +∞ | +∞ + i0 | +∞ cis y | +∞ + iNaN | +∞ + iNaN |
| NaN | NaN + i0 | NaN + iNaN | NaN + iNaN | NaN + iNaN |

log (log10 the same, each finite part divided by ln 10):

| x \ y | +0 | finite, > 0 | +∞ | NaN |
|---|---|---|---|---|
| -∞ | +∞ + iπ | +∞ + iπ | +∞ + i3π/4 | +∞ + iNaN |
| -0 | -∞ + iπ | value | +∞ + iπ/2 | NaN + iNaN |
| +0 | -∞ + i0 | value | +∞ + iπ/2 | NaN + iNaN |
| other finite | value | value | +∞ + iπ/2 | NaN + iNaN |
| +∞ | +∞ + i0 | +∞ + i0 | +∞ + iπ/4 | +∞ + iNaN |
| NaN | NaN + iNaN | NaN + iNaN | +∞ + iNaN | NaN + iNaN |

sqrt:

| x \ y | +0 | finite, > 0 | +∞ | NaN |
|---|---|---|---|---|
| -∞ | +0 + i∞ | +0 + i∞ | +∞ + i∞ | NaN + i∞ |
| finite | value (±0: +0 + i0) | value | +∞ + i∞ | NaN + iNaN |
| +∞ | +∞ + i0 | +∞ + i0 | +∞ + i∞ | +∞ + iNaN |
| NaN | NaN + iNaN | NaN + iNaN | +∞ + i∞ | NaN + iNaN |

sinh (odd):

| x \ y | +0 | finite, > 0 | +∞ | NaN |
|---|---|---|---|---|
| +0 | +0 + i0 | +0 cos y + i sin y | +0 + iNaN | +0 + iNaN |
| finite, > 0 | sinh x + i0 | value | NaN + iNaN | NaN + iNaN |
| +∞ | +∞ + i0 | +∞ cis y | +∞ + iNaN † | +∞ + iNaN † |
| NaN | NaN + i0 | NaN + iNaN | NaN + iNaN | NaN + iNaN |

cosh (even):

| x \ y | +0 | finite, > 0 | +∞ | NaN |
|---|---|---|---|---|
| +0 | 1 + i0 | cos y + i0 sin y | NaN + i0 † | NaN + i0 † |
| finite, > 0 | cosh x + i0 | value | NaN + iNaN | NaN + iNaN |
| +∞ | +∞ + i0 | +∞ cis y | +∞ + iNaN | +∞ + iNaN |
| NaN | NaN + i0 | NaN + iNaN | NaN + iNaN | NaN + iNaN |

tanh (odd):

| x \ y | +0 | finite, > 0 | +∞ | NaN |
|---|---|---|---|---|
| +0 | +0 + i0 | +0 + i tan y | +0 + iNaN | +0 + iNaN |
| finite, > 0 | tanh x + i0 | value | NaN + iNaN | NaN + iNaN |
| +∞ | 1 + i0 | 1 + i0 sin 2y | 1 + i0 | 1 + i0 |
| NaN | NaN + i0 | NaN + iNaN | NaN + iNaN | NaN + iNaN |

asinh (odd):

| x \ y | +0 | finite, > 0 | +∞ | NaN |
|---|---|---|---|---|
| +0 | +0 + i0 | value | +∞ + iπ/2 | NaN + iNaN |
| finite, > 0 | asinh x + i0 | value | +∞ + iπ/2 | NaN + iNaN |
| +∞ | +∞ + i0 | +∞ + i0 | +∞ + iπ/4 | +∞ + iNaN |
| NaN | NaN + i0 | NaN + iNaN | ∞ + iNaN, the infinity of the NaN's sign | NaN + iNaN |

acosh:

| x \ y | +0 | finite, > 0 | +∞ | NaN |
|---|---|---|---|---|
| -∞ | +∞ + iπ | +∞ + iπ | +∞ + i3π/4 | +∞ + iNaN |
| ±0 | +0 + iπ/2 | value | +∞ + iπ/2 | NaN + iπ/2 † |
| other finite | value | value | +∞ + iπ/2 | NaN + iNaN |
| +∞ | +∞ + i0 | +∞ + i0 | +∞ + iπ/4 | +∞ + iNaN |
| NaN | NaN + iNaN | NaN + iNaN | +∞ + iNaN | NaN + iNaN |

atanh (odd):

| x \ y | +0 | finite, > 0 | +∞ | NaN |
|---|---|---|---|---|
| +0 | +0 + i0 | +0 + i atan y | +0 + iπ/2 | +0 + iNaN |
| finite, > 0 | value (at 1: +∞ + i0) | value | +0 + iπ/2 | NaN + iNaN |
| +∞ | +0 + iπ/2 | +0 + iπ/2 | +0 + iπ/2 | +0 + iNaN |
| NaN | NaN + iNaN | NaN + iNaN | 0 + iπ/2, the zero of the NaN's sign | NaN + iNaN |

acos:

| x \ y | +0 | finite, > 0 | +∞ | NaN |
|---|---|---|---|---|
| -∞ | π - i∞ | π - i∞ | 3π/4 - i∞ | NaN - i∞ |
| ±0 | π/2 - i0 | value | π/2 - i∞ | π/2 + iNaN |
| other finite | value | value | π/2 - i∞ | NaN + iNaN |
| +∞ | +0 - i∞ | +0 - i∞ | π/4 - i∞ | NaN - i∞ |
| NaN | NaN + iNaN | NaN + iNaN | NaN - i∞ | NaN + iNaN |
