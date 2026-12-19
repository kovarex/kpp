// cppinput: a bare call that C++ finds as the library's (sort, through Freestyle's `using namespace std;` or Cycles'
// `using std::sort;` in namespace ccl) is written std:: where the program's global function of that name is declared
// only in files this file's translation unit does not read: Blender's Mantaflow (general.h) and Bullet declare global
// sort functions of 2, 3 and 4 parameters, which Freestyle's BoxGrid.cpp and Cycles' bvh/sort.cpp never include. Until
// 2026-12-19 every global function of the program counted, so these calls stayed bare and kpp's bare sort found the
// global one alone: "the call of sort gives 3 arguments, and sort takes 4 arguments" (14 errors of kpp's check of
// Blender). A file that includes general.h keeps its bare sort, the global one.
#include <algorithm>
#include <vector>

using namespace std;

int sortedFour();
namespace ccl
{
	int sortedDescending();
}

namespace Freestyle
{
	static bool shallower(double a, double b) { return a < b; }

	double firstAfterSort()
	{
		vector<double> faces = {3.5, 1.5, 2.5};
		sort(faces.begin(), faces.end(), shallower);
		return faces[0];
	}
}

int main()
{
	int failures = 0;
	if (Freestyle::firstAfterSort() != 1.5) ++failures;
	if (ccl::sortedDescending() != 987521) ++failures;
	if (sortedFour() != 1234) ++failures;
	return failures;
}
