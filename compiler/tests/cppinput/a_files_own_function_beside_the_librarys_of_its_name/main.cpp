// The file's own `static` functions of a library function's name have the file's name after theirs in kpp (minOfwhole), so the calls that
// C++ gives to the library's, beside them by `using namespace std;`, are written as the library's: `min(1.5, 2.5)` and `min(s, t)` were
// minOfwhole's until 2026-12-29, the first of them silently, 101.
#include <string>

int whole();
int part();

int main() { return whole() != 0 ? whole() : part(); }
