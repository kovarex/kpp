// What the tests of main.cpp test.
#pragma once
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <string>
#include <tuple>
#include <vector>

namespace numbers {

struct Point {
  float x, y;
};

inline bool is_even(int number) { return number % 2 == 0; }

inline float area(bool circle, float size) { return circle ? 3.14159f * size * size : size * size; }

inline std::vector<int> first_primes(int count)
{
  std::vector<int> primes;
  for (int n = 2; int(primes.size()) < count; n++) {
    bool divided = false;
    for (int prime : primes)
      divided |= n % prime == 0;
    if (!divided)
      primes.push_back(n);
  }
  return primes;
}

inline int divide(int a, int b)
{
  if (b == 0) {
    fprintf(stderr, "%d is divided by zero\n", a);
    abort();
  }
  return a / b;
}

[[noreturn]] inline void finish(int code) { exit(code); }

}  // namespace numbers
