#pragma once

struct Shelf
{
  int count = 3;
};

// A macro whose text stands on the next line is read as one on one line: another name of a class, an alias, where a constant
// would have a type for its value.
#define SHARED_SHELF \
  Shelf /* the one that all use */

template<typename T>
struct Returned : SHARED_SHELF
{
  // Eigen's ReturnByValue.h: the class of the long name, which a compiler's errors show.
#define Unusable \
  YOU_ARE_TRYING_TO_ACCESS_A_SINGLE_COEFFICIENT

  class Unusable
  {
  public:
    Unusable(int value) : value(value) {}
    int value;
  };
  Unusable coeff() const { return Unusable(4); }
#undef Unusable
};

// (a value's stays a constant)
#define ROWS_OF_ALL \
  7
