// Catch2's tests (its single header, which the conversion does not read) as kpp's own.
#include "catch2/catch.hpp"
#include <stdexcept>
#include <vector>

static int twice(int x)
{
	return 2 * x;
}

static void checkTwice(int x)
{
	CHECK(twice(x) == x + x);
}

struct Counter
{
	int count = 3;
	bool empty() const { return count == 0; }
};

TEST_CASE("Twice - small numbers")
{
	CHECK(twice(2) == 4);
	REQUIRE(twice(0) == 0);
	CHECK((twice(3) == 6));
	CHECK_FALSE(twice(1) == 3);
	REQUIRE_FALSE(twice(1) == 5);
	checkTwice(7);
}

TEST_CASE("Twice, negative numbers", "[math]") {
	CHECK(twice(-2) == -4);
}

TEST_CASE_METHOD(Counter, "Counter - starts at three")
{
	CHECK(count == 3);
	CHECK_FALSE(empty());
}

TEST_CASE("Sections run apart")
{
	std::vector<int> values = {1, 2, 3};

	SECTION("Push back") {
		values.push_back(4);
		CHECK(values.size() == 4);
	}

	SECTION("Pop back") {
		values.pop_back();
		CHECK(values.size() == 2);
	}
}

static std::vector<int> odd = {1, 3, 5};

TEST_CASE("Generated values")
{
	int value = GENERATE(from_range(std::begin(odd), std::end(odd)));

	auto isOdd = [](int x) { return x % 2 == 1; };
	INFO("odd value " << value);
	CAPTURE(value);
	CHECK(isOdd(value));
}

TEST_CASE("Generated list")
{
	int small = GENERATE(1, 2, 3);

	CHECK(small < 4);
	if (small > 3) FAIL("too big: " << small);
}

static int parse(int x)
{
	if (x < 0) throw std::invalid_argument("negative");
	return x;
}

TEST_CASE("Throwing")
{
	int parsed = 0;
	REQUIRE_NOTHROW(parsed = parse(5));
	CHECK(parsed == 5);
	REQUIRE_THROWS_AS(parse(-1), std::invalid_argument);
}
