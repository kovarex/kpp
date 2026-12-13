// cppinput: <complex>'s complex<T> is the library's Complex<T>, and the functions of a complex number keep their std
// names: real, imag, arg, norm, conj, proj and polar, and those <cmath> has too (sqrt, abs, exp, acos, atan, log10, tan,
// sinh, ...), which the library's std declares for a complex number beside C's for a double. Eigen's and Blender's
// compositor's complex numbers were "not declared" until 2026-12-13, std::real and std::tan of one were written bare
// (C's tan, which takes no complex number), and std::acos, std::atan and std::log10 as C's ::acos, ::atan and ::log10.
#include <cmath>
#include <complex>

double measure(std::complex<double> z)
{
  std::complex<double> root = std::sqrt(z);
  return std::abs(root) + std::arg(std::conj(z)) + std::real(std::acos(root)) + std::imag(std::atan(z)) +
         std::real(std::log10(z)) + std::log10(std::abs(z)) + std::norm(std::tan(z)) + std::real(std::sinh(z));
}

std::complex<float> turned(const std::complex<float>& z, float angle) { return z * std::polar(1.0f, angle); }

int main()
{
  std::complex<double> z(3.0, 4.0);
  return measure(z) != 0 && std::real(turned(std::complex<float>(1.0f, 0.0f), 0.0f)) == 1.0f ? 0 : 1;
}
