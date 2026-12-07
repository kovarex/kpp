// Catch2's sections as kpp's tests: a section's statements go one level out into its test, unless one of them
// declares a name that a statement of the test outside sections declares, which C++'s section block hides: that
// block stays (kpp declares a name once in a block, as C++ does).
#include "catch2/catch.hpp"

struct Reading
{
	int value = 0;
	bool valid = false;
};

static Reading readPacket(int x)
{
	return Reading{x, x > 0};
}

TEST_CASE("Packets")
{
	bool valid = readPacket(1).valid;
	int first = 1, second = 2;
	CHECK(valid);
	CHECK(first + second == 3);

	SECTION("Bound again") {
		auto [value, valid] = readPacket(-1);
		CHECK(!valid);
		CHECK(value == -1);
	}

	SECTION("Second again") {
		int second = first + 2;
		CHECK(second == 3);
	}

	SECTION("New names only") {
		int third = first + second;
		CHECK(third == 3);
	}
}
