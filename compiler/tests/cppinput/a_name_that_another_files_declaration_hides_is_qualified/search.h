#pragma once
#include "base.h"
namespace geo::shapes
{
struct Search
{
  Kind kind{Round};
};
int found(const Search& search);
}
