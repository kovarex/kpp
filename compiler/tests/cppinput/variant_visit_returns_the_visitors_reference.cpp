// std::visit returns what its visitor returns, a reference too, and its arguments live until the end of the full
// expression around it: `std::visit(Pick{}, slot).Add(4)` adds to the alternative Pick returns, and
// `std::visit(Pick{}, number).weight` reads the spare of a Pick that is still there. The rewrite was a lambda holding
// the visitor and the variant as its locals and returning by value: Add changed a copy, a silent wrong answer.
#include <variant>

struct Cargo {
	int weight;
	void Add(int w) { weight += w; }
};
using Slot = std::variant<int, Cargo>;

struct Pick {
	Cargo spare{0};
	Cargo &operator()(int &) { return spare; }
	Cargo &operator()(Cargo &c) { return c; }
};

int main()
{
	Slot slot = Cargo{3};
	std::visit(Pick{}, slot).Add(4);
	Slot number = 5;
	int spare = std::visit(Pick{}, number).weight;
	return std::get<Cargo>(slot).weight == 7 && spare == 0 ? 0 : 1;
}
