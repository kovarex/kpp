// cppinput: std::views::drop is the library's dropView, in a call and after `|`, and std::ranges::drop_view(range, n)
// makes one; std::ranges::lexicographical_compare is the library's std::ranges::lexicographicalCompare; and a view's
// class that C++ writes out with its template arguments is the library's class of the view, its ref_view of a container
// the container, which the view refers to. As Blender writes them: Block::buttons() returns
// `std::ranges::transform_view<std::ranges::ref_view<const Vector<std::unique_ptr<Button>>>, Button &(*)(const
// std::unique_ptr<Button> &)>`, interface_query.cc loops over `but->block->buttons() |
// std::views::drop(but->block->but_index(but) + 1)`, and mesh_validate.cc orders two spans by
// std::ranges::lexicographical_compare.
#include <algorithm>
#include <cstdint>
#include <memory>
#include <ranges>
#include <span>
#include <vector>

struct Button {
	int32_t id = 0;
};

struct Block {
	std::vector<std::unique_ptr<Button>> buttons_ptrs;

	static Button &button_ptr_dereference(const std::unique_ptr<Button> &button)
	{
		return *button;
	}

	std::ranges::transform_view<std::ranges::ref_view<const std::vector<std::unique_ptr<Button>>>,
	                            Button &(*)(const std::unique_ptr<Button> &)>
	buttons() const
	{
		return this->buttons_ptrs | std::views::transform(button_ptr_dereference);
	}

	int32_t but_index(const Button *but) const
	{
		int32_t i = 0;
		for (const Button &button : this->buttons()) {
			if (&button == but) return i;
			i++;
		}
		return -1;
	}
};

static std::ranges::take_view<std::ranges::ref_view<std::vector<int32_t>>> first_two(std::vector<int32_t> &values)
{
	return values | std::views::take(2);
}

static bool before(std::span<const int32_t> a, std::span<const int32_t> b)
{
	return std::ranges::lexicographical_compare(a, b);
}

int main()
{
	Block block;
	for (int32_t i = 1; i <= 4; i++) {
		block.buttons_ptrs.push_back(std::make_unique<Button>(Button{i}));
	}
	const Button *active = block.buttons_ptrs[1].get();
	int32_t after = 0;
	for (Button &button : block.buttons() | std::views::drop(block.but_index(active) + 1)) {
		after = after * 10 + button.id;
		button.id *= 10;
	}
	if (after != 34) return 1;
	if (block.buttons_ptrs[3]->id != 40 || block.buttons_ptrs[1]->id != 2) return 2;

	std::vector<int32_t> values = {5, 6, 7};
	int32_t sum = 0;
	for (int32_t value : first_two(values)) sum += value;
	if (sum != 11) return 3;
	int32_t dropped = 0;
	for (int32_t value : std::views::drop(values, 1)) dropped += value;
	if (dropped != 13) return 4;
	auto tail = std::ranges::drop_view(values, 2);
	if (*tail.begin() != 7 || tail.size() != 1) return 5;

	std::vector<int32_t> a = {1, 2, 3};
	std::vector<int32_t> b = {1, 2, 4};
	if (!before(a, b) || before(b, a) || before(a, a)) return 6;
	return 0;
}
