// A file that includes general.h: its bare sort is the global one, as C++'s unqualified lookup finds it
#include "general.h"

int sortedFour()
{
	int a = 4, b = 1, c = 3, d = 2;
	sort(a, b, c, d);
	return a * 1000 + b * 100 + c * 10 + d;
}
