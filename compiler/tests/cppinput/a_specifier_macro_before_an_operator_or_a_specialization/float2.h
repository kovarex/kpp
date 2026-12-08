#pragma once

#include "defines.h"

struct float2 {
  float x, y;
};

ccl_device_inline float2 make_float2(const float x, const float y)
{
  float2 a = {x, y};
  return a;
}

template<typename T> ccl_device_inline T make_zero();

ccl_device_template_spec float make_zero()
{
  return 0.0f;
}

ccl_device_template_spec float2 make_zero()
{
  return make_float2(0.0f, 0.0f);
}

ccl_device_inline float2 operator-(const float2 &a)
{
  return make_float2(-a.x, -a.y);
}

ccl_device_inline float2 operator+(const float2 a, const float2 b)
{
  return make_float2(a.x + b.x, a.y + b.y);
}

ccl_device_inline float2 operator*(const float2 a, const float f)
{
  return make_float2(a.x * f, a.y * f);
}

template<int l, int m> ccl_device_inline float polynomial(const float2 v);

ccl_device_template_spec float polynomial<0, 0>(const float2 /*v*/)
{
  return 0.5f;
}

ccl_device_template_spec float polynomial<1, 0>(const float2 v)
{
  return 2.0f * v.x;
}

ccl_device_forceinline ccl_global float *first_of(ccl_global float *buffer)
{
  return buffer;
}
