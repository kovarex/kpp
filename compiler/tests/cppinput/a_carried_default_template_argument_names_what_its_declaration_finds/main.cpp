#include "modes.h"

using namespace geo;

template <geo::Mode M> int mesh::speed(int n)
{
	return n * int(M);
}

template <typename T> int geo::mesh::tagged()
{
	return T::value;
}

template <typename T, typename U, typename V> int mesh::sum()
{
	return T::value + U::value + V::value;
}

template <typename T> struct geo::mesh::Holder
{
	int size() const { return T::value; }
};

// declared in this file
namespace local
{
	struct Tag { static const int value = 7; };
	template <typename T = Tag> int pick();
}

template <typename T> int local::pick()
{
	return T::value;
}

int main()
{
	if (geo::mesh::speed(2) != 40)
		return 1;
	if (geo::mesh::tagged() != 100)
		return 2;
	if (geo::mesh::sum<geo::Tag>() != 100 + 200 + 1000)
		return 3;
	if (geo::mesh::Holder<>().size() != 100)
		return 4;
	if (local::pick() != 7)
		return 5;
	return 0;
}
