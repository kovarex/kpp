#pragma once
namespace lib
{
  struct Board { int cells = 9; };
  namespace units { inline int scale() { return 10; } namespace fine { inline int step() { return 3; } } }
}
using namespace lib;
