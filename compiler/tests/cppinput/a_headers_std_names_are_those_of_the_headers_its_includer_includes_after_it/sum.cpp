// A source file that reads record.h after std_all.h.
#include "std_all.h"
#include "record.h"

int recordTotal(const Record &record)
{
  vector<int> values;
  for (int i = 0; i < record.size; ++i)
    values.push_back(int(record.data[i]));
  return total(values);
}
