// Cycles (bvh/sort.cpp, scene/stats.cpp): a bare sort in namespace ccl is the library's through util/algorithm.h's
// `using std::sort;`, of pointers too, which no argument's namespace adds to; general.h's global sort is in no
// translation unit of this file
#include <vector>
#include "algorithm.h"

namespace ccl
{
	static bool greater(int a, int b) { return a > b; }

	int sortedDescending()
	{
		std::vector<int> v = {2, 5, 1};
		sort(v.begin(), v.end(), greater);
		int data[3] = {7, 9, 8};
		sort(data, data + 3, greater);
		return v[0] * 100 + v[1] * 10 + v[2] + data[0] * 100000 + data[1] * 10000 + data[2] * 1000;
	}
}
