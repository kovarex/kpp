// cppinput: a header's `using std::NAME;` in a namespace is the files' that its includer includes after it too, and those
// files' own includes, as C++'s translation unit reads them after it (Eigen's module header Eigen/Core includes
// util/Meta.h, whose namespace internal has `using std::true_type;`, before Core/CoreEvaluators.h, which names
// `internal::true_type` and `true_type` and includes nothing of its own: they were not std's there, 39 "not declared"
// errors of Eigen's conversion). Only where every translation unit reads them after it: record.h, which sum.cpp reads
// after std_all.h's `using namespace std;` and this file without it, keeps its own names.
#include "core.h"
#include "record.h"

int recordTotal(const Record &record);

int main()
{
  lib::evaluator<char> small;
  lib::evaluator<long> large;
  float values[3] = {1.0f, 2.0f, 3.0f};
  Record record = {3, values};
  return small.run() == 1 && large.run() == 2 && lib::internal::linear_access::value && recordTotal(record) == 6 &&
                 first(record) == 1.0f
             ? 0
             : 1;
}
