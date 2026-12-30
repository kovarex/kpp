// cppinput: The body of a Catch2 test is converted as a function's is: a `switch` gets its `fallthrough;` and loses its last
// `break;`, also in a SECTION, and a member of the fixture its `this->`.
// found by the same of GoogleTest's (Blender's tests)
#include "catch2/catch.hpp"

struct Counter
{
	int count = 3;
};

TEST_CASE("Runs on to the next case")
{
	int sum = 0;
	for (int i = 0; i < 3; ++i)
		switch (i)
		{
			case 0: sum += 1;
			case 1: sum += 10; break;
			default: sum += 100;
		}
	CHECK(sum == 121);
	SECTION("In a section")
	{
		switch (sum)
		{
			case 121: sum = 0;
			case 1: ++sum; break;
			default: sum = 7;
		}
		CHECK(sum == 1);
	}
}

TEST_CASE_METHOD(Counter, "Counter - runs on", "[fixture]")
{
	switch (count)
	{
		case 3: ++count;
		case 4: ++count; break;
		default: count = 0;
	}
	CHECK(count == 5);
}
