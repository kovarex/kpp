// cppinput: after `using namespace std::chrono;` (which kpp has no form of: the converter removes it) std::chrono's
// names are found bare to the end of the block, and the converter writes them as it writes `std::chrono::NAME`, the
// library's time types and functions. A name the block declares itself is its own from there on (`int hours`), C's
// floor of a number stays C's, and chrono's floor is the one given a template argument. As OpenTTD measures time
// (framerate_gui.cpp's GetPerformanceTimer and newgrf_profiling.cpp's BeginResolve:
// `using namespace std::chrono; return time_point_cast<microseconds>(high_resolution_clock::now()).time_since_epoch().count();`).
#include <chrono>
#include <cmath>
#include <cstdint>

static uint64_t GetPerformanceTimer()
{
	using namespace std::chrono;
	return (uint64_t)time_point_cast<microseconds>(high_resolution_clock::now()).time_since_epoch().count();
}

static int Measure()
{
	using namespace std::chrono;
	int failures = 0;
	steady_clock::time_point start = steady_clock::now();
	milliseconds waited = duration_cast<milliseconds>(microseconds(2500));
	if (waited.count() != 2) ++failures;
	if (floor<seconds>(milliseconds(2500)).count() != 2) ++failures;
	if (floor(2.5) != 2.0) ++failures;
	int hours = 2;
	if (hours * 60 != 120) ++failures;
	duration<double> half(0.5);
	if (half.count() != 0.5) ++failures;
	if (steady_clock::now() < start) ++failures;
	return failures;
}

int main()
{
	int failures = Measure();
	uint64_t first = GetPerformanceTimer();
	if (GetPerformanceTimer() < first) ++failures;
	return failures;
}
