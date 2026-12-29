// cppinput: where the conversion does not know whether C++ calls the program's function or the library's of its name, both are named by using-declarations in the block around the call: where there is none, where the file's own function has another name in kpp, for a name that is written with a namespace that has both, and where no header that the file includes is known to declare the library's, the conversion is an error that says so, never a call of one of the two
#include <algorithm>
#include <unistd.h>

namespace io
{
int close(double file) { return file > 0; }
int tolower(double letter) { return letter > 0; }
}
using namespace io;
int closed = close(-1);

using namespace std;
static int max(int a, int b) { return a > b ? a : b; }
template<typename T>
T largest(T a, T b)
{
  return max(a, b);
}

namespace lib
{
using std::min;
inline int min(int a, int b) { return a < b ? a : b; }
}
template<typename T>
T smallest(T a, T b)
{
  return lib::min(a, b);
}

int main() { return closed + largest(1, 2) + smallest(1, 2) + tolower('a'); }
