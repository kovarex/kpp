// cppinput: a statement's pointer to an array, or reference to one, after a type's plain name (`uint (*rows)[3] =
// grid;`), which C++ reads as a declaration ([stmt.ambig] 1), is written after the qualifier of the type's declaration
// (`::uint (*rows)[3] = grid;`), after which kpp's grammar reads a declaration too (design.md 22, "Parenthesised
// declarators"): a typedef's, a struct's, a namespace's typedef, a class's member type, an unnamed namespace's struct,
// a comma's further declarators, a for's. Its names are locals: `tally` is the local where a using-directive finds
// geo's function of the name. The conversion left the name bare, which kpp reads as a call, indexed or assigned to
// (`rows` not declared), and wrote the local `tally` as `geo::tally`.
typedef unsigned int uint;
struct Pair
{
	int a;
	int b;
};
namespace
{
	struct Cell
	{
		int value;
	};
}
namespace geo
{
	typedef float coord;
	int tally(int n) { return n + 100; }
	int sum(const coord (*values)[2], int count)
	{
		coord(*end)[2] = nullptr;
		end = const_cast<coord(*)[2]>(values) + count;
		int total = 0;
		for (coord(*v)[2] = const_cast<coord(*)[2]>(values); v != end; ++v)
			total += int((*v)[0] + (*v)[1]);
		return total;
	}
	class Board
	{
	public:
		typedef int Row[2];
		int corner()
		{
			Row(*row) = squares;
			return row[1][1];
		}
		Row squares[2] = {{1, 2}, {3, 4}};
	};
}
using namespace geo;

int main()
{
	uint grid[2][3] = {{1, 2, 3}, {4, 5, 6}};
	uint(*rows)[3] = grid;
	uint(*first)[3], (*second)[3] = grid + 1;
	first = grid;
	Pair pairs[1][2] = {{{1, 2}, {3, 4}}};
	Pair(*pairRows)[2] = pairs;
	uint(&last)[3] = grid[1];
	uint(*tally)[3] = grid + 1;
	Cell cells[2][2] = {{{5}, {6}}, {{7}, {8}}};
	Cell(*cellRow)[2] = cells + 1;
	geo::coord values[2][2] = {{1.5f, 2.5f}, {3.0f, 4.0f}};
	geo::Board board;
	int failures = rows[1][2] != 6;
	failures += first[0][1] != 2 || second[0][0] != 4;
	failures += pairRows[0][1].b != 4;
	failures += last[2] != 6;
	failures += tally[0][1] != 5;
	failures += cellRow[0][1].value != 8;
	failures += geo::sum(values, 2) != 11;
	failures += board.corner() != 4;
	return failures;
}
