#pragma once
#include <cstdint>
#include <cstddef>

namespace crypto
{
uint8_t low(uint32_t x);
int64_t add(int32_t a, int8_t b);
uint64_t wide(uint8_t x);
double scale(double x);
}
