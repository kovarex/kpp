// cppinput: the declarations that a macro's uses write stay where a declaration after the uses goes or changes. The parser
// reads such uses as specifiers of the declaration after them, and its removal took them along: OpenTTD's command headers
// lost 44 of their 146 `DEF_CMD_TRAIT(...)` lines, each a `template <> struct CommandTraits<...> { ... };`, with the
// forward declaration of a callback after them (depot_cmd.h's `void CcCloneVehicle(...);`), silently. A source file's
// static after one is written private, its static gone (newgrf_storage.cpp's `static std::set<...>
// *_changed_storage_arrays` after INSTANTIATE_POOL_METHODS(PersistentStorage) stayed a global static). A use of a macro whose
// body ends in a use of another that writes a declaration writes one too: OpenTTD's airport.cpp has `AIRPORT(country, 0, true)`,
// AIRPORT's body `AIRPORT_GENERIC(name, ...)` and AIRPORT_GENERIC's `static const AirportFTAClass _airportfta_ ## name(...);`,
// and its eleven airports' state machines went with the forward declaration of a static function after them. Such an object,
// constructed by parentheses after its specifiers (`static const`), is written with braces, as one without them is.
#include "build_cmd.h"

#define DEFINE_COUNTER(name_) int name_##Count() { return 7; }

DEFINE_COUNTER(Build)
static int _built = 0;

struct Size
{
	Size(int value) : value(value) {}
	int value;
};

#define DEFINE_SIZE(name_, value_) static const Size _size_##name_(value_);
#define SIZE(name_, extra_) DEFINE_SIZE(name_, 3 + (extra_))

SIZE(small, 0)
SIZE(large, 2)

static int Twice(int x);

int CmdBuild(int x) { return x + 1; }
int CmdRemove(int x) { return x - 1; }

void CcBuild(int result, int tile)
{
	_built = result + tile;
}

static int Twice(int x)
{
	return 2 * x;
}

int main()
{
	CcBuild(2, 3);
	return _built == 5 && BuildCount() == 7 && Traits<1>::proc(1) == 2 && Traits<2>::proc(1) == 0 && Traits<2>::number == 2 &&
		Twice(_size_small.value + _size_large.value) == 16 ? 0 : 1;
}
