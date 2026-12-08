// cppinput: a name in offsetof's member designator is the member's, which C++ looks up in the class alone: after a
// source file's `using namespace std;` it stays bare where it is a name of the library too (std::data, std::size), as a
// member reached through `.` does. Mantaflow's pvec3.cpp says `offsetof(PbVec3, data)` after `using namespace std;`:
// until 2026-12-08 written `offsetof(PbVec3, std::data)`, an error at which kpp's check lost the rest of the file.
#include <cstddef>
#include <vector>

using namespace std;

struct Cell
{
  float data[3];
  int size;
};

int main()
{
  vector<int> values;
  values.push_back(1);
  return offsetof(Cell, data) == 0 && offsetof(Cell, size) == 3 * sizeof(float) && values.size() == 1 ? 0 : 1;
}
