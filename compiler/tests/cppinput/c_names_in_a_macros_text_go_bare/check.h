#pragma once

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#define CHECK(x) \
  ((x) ? 0 : (std::fprintf(stderr, "%s:%d: '%s' is false\n", "check.h", __LINE__, #x), std::exit(1), 1))
#define WRITE_TO(out, x) std::snprintf(out, sizeof(out), "%s = %d", #x, x)
#define SAME(a, b) (std::strcmp(a, b) == 0)
#define LENGTH(x) int(std::strlen(x))
#define ROOT(x) std::sqrt(x)
