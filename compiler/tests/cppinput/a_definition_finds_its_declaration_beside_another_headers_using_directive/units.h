#pragma once
namespace units
{
  struct Length { int millimetres; };
}
int rounded(units::Length l);
int rounded(double metres);
using Length = units::Length;
