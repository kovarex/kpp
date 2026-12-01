// cppinput: a function declared through a function type's alias goes, as C++ reads it as the function's declaration:
// one a header declares and another file defines (OpenTTD's command headers, `CommandCallback CcBuildAirport;` beside
// `typedef void CommandCallback(Commands cmd, const CommandCost &result, TileIndex tile);`, airport_gui.cpp defining
// it: 12 errors "'CcBuildAirport' is declared here and at ...") and one declared before its definition in its file
// through a class's alias of a class template's member alias, a std::conditional_t of two function types, which the
// converter does not see through (vehicle_gui.cpp's `static BaseVehicleListWindow::VehicleIndividualSortFunction
// VehicleNumberSorter;`, GUIList's SortFunction: 18)
#include <cstddef>
#include <type_traits>
#include "callbacks.h"

template <typename T, typename P = std::nullptr_t>
struct SortedList
{
	using SortFunction = std::conditional_t<std::is_same_v<P, std::nullptr_t>, bool(const T &, const T &), bool(const T &, const T &, const P)>;
};

typedef SortedList<int> IntList;

struct ListWindow
{
	typedef IntList::SortFunction IndividualSortFunction;
};

static ListWindow::IndividualSortFunction ByValue;
static ListWindow::IndividualSortFunction ByValueDescending;

int _built = 0;

static bool ByValue(const int &a, const int &b)
{
	return a < b;
}

static bool ByValueDescending(const int &a, const int &b)
{
	return a > b;
}

void CcBuild(int result, int tile)
{
	_built = result + tile;
}

int main()
{
	Callback *callback = &CcBuild;
	callback(2, 3);
	ListWindow::IndividualSortFunction *sorters[] = {&ByValue, &ByValueDescending};
	return _built == 5 && sorters[0](1, 2) && sorters[1](2, 1) ? 0 : 1;
}
