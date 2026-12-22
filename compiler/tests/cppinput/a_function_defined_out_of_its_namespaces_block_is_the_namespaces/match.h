#pragma once
namespace outer
{
struct Tag { int value; };
int matchOf(const Tag& tag);
namespace inner { int matchOf(int value); }
}
