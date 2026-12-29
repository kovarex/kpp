// cppinput: a member of the function's class whose value {fmt}'s to_string gets through a cast keeps its this->, which the cast's parentheses took with them until 2026-12-29 (a member alone is written anew with them), so that the converted code named the global of its name until the pass that writes this. at bare members
#include <fmt/format.h>
#include <string>

enum Dir { North, East, South };
int format_as(Dir dir) { return int(dir); }

Dir way = East;

struct Gate
{
	Dir way = South;
	std::string shown() const { return fmt::to_string(way); }
	std::string of(const Gate &other) const { return fmt::to_string(other.way) + fmt::to_string(way); }
};

int main()
{
	Gate gate, other;
	other.way = North;
	return gate.shown() == "2" && gate.of(other) == "02" && fmt::to_string(way) == "1" ? 0 : 1;
}
