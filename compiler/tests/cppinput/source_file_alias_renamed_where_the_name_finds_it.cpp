// cppinput: a source file's namespace-scope alias named as another file's alias gets its file's name after it (in C++
// it is the file's own, in kpp every namespace-scope name is the program's), where the name finds it: in a member
// function of a class that declares an alias of that name too, the name is the class's and stays (Unreal's
// PluginManager.cpp: its namespace DiscoveredPluginMapUtils' `using FDiscoveredPluginMap = TMap<...>;`, and
// FPluginManager's own FDiscoveredPluginMap, which FPluginManager's member functions name; Small, of a type the
// class's converts to, was the file's there), and a struct's own name, in it too, is the struct its alias names
// (lz4.h's `typedef struct LZ4_stream_t_internal LZ4_stream_t_internal;`).
#include "manager.h"

using Small = int;

typedef struct Link Link;
struct Link
{
	Link* next;
	int value;
};

int Sum(const Link* link)
{
	return link ? link->value + Sum(link->next) : 0;
}

struct Pair
{
	int size = 2;
};

namespace MapUtils
{
	using Map = Pair;

	int Size()
	{
		Map map;
		return map.size;
	}
}

int Manager::Count() const
{
	Map copy = map;
	return copy.size;
}

int Manager::Add(const Map& other) const
{
	return Count() + other.size;
}

int Manager::Wrapped() const
{
	Small value = 255;
	++value;
	return value;
}

int Manager::Linked() const
{
	Link value = 3;
	return value;
}

int Doubled(Small value)
{
	return value * 2;
}

int main()
{
	Manager manager;
	Manager::Map other;
	Link first{nullptr, 1};
	Link second{&first, 2};
	return manager.Count() == 1 && manager.Add(other) == 2 && MapUtils::Size() == 2 && manager.Wrapped() == 0 &&
		manager.Linked() == 3 && Doubled(200) == 400 && Sum(&second) == 3 ? 0 : 1;
}
