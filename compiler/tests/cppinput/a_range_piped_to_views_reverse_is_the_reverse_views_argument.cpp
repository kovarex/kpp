// cppinput: `range | std::views::reverse` is std::reverseView(range), where C++'s std::views::reverse is an object that
// `|` applies to the range on its left and kpp's reverseView a function, which has no `|` form. As Blender writes it:
// a range-for's range (attribute_storage.cc's `renamed | std::views::reverse`), a member function's result after a
// take (interface_handlers.cc's `block->buttons() | std::views::take(block->but_index(actbut)) |
// std::views::reverse`), and here before a transform too.
#include <cstdint>
#include <ranges>
#include <span>
#include <vector>

struct Block {
	std::vector<int32_t> values;

	std::span<const int32_t> buttons() const { return std::span<const int32_t>(values.data(), values.size()); }

	int32_t index_of(int32_t value) const
	{
		for (int32_t i = 0; i < int32_t(values.size()); i++) {
			if (values[i] == value) return i;
		}
		return -1;
	}
};

int main()
{
	std::vector<int32_t> renamed = {1, 2, 3, 4};
	int32_t weighted = 0, place = 1;
	for (int32_t &value : renamed | std::views::reverse) {
		weighted += value * place++;
	}
	if (weighted != 4 * 1 + 3 * 2 + 2 * 3 + 1 * 4) return 1;

	Block block{{5, 6, 7, 8}};
	const Block *active = &block;
	int32_t first = -1;
	for (const int32_t value : active->buttons() | std::views::take(active->index_of(7)) | std::views::reverse) {
		first = value;
		break;
	}
	if (first != 6) return 2;

	int32_t last = 0;
	for (int32_t value : block.buttons() | std::views::reverse | std::views::transform([](int32_t v) { return v * 10; })) {
		last = value;
	}
	if (last != 50) return 3;
	return 0;
}
