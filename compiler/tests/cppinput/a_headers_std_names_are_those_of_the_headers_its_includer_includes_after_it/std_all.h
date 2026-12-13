// A header with `using namespace std;`, which one source file includes before record.h and the other does not.
#pragma once
#include <vector>
using namespace std;

inline int total(const vector<int>& values)
{
  int sum = 0;
  for (int value : values)
    sum += value;
  return sum;
}
