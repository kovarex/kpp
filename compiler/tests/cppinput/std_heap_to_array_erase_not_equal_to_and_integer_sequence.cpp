// cppinput: C++'s push_heap and pop_heap, to_array, C++20's erase of a value from a sequence, not_equal_to,
// integer_sequence and make_integer_sequence are the library's pushHeap and popHeap, toArray, erase, NotEqualTo,
// IntegerSequence and MakeIntegerSequence. As OpenTTD's sprite cache and script priority queue (a heap in a vector), its
// NewGRF action 5 table and flat set test (`to_array<T>({...})`), its company colours (`erase(colours, c->colour)`), its
// NewGRF action 2 (`adjacent_find(..., not_equal_to<>())`) and its command table (`MakeCommandsFromTraits` of a
// make_integer_sequence of the commands' underlying type).
#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <utility>
#include <vector>

template <typename T, T... i>
constexpr T SumOf(std::integer_sequence<T, i...>) noexcept
{
	return (T(0) + ... + i);
}

int main()
{
	std::vector<int> heap;
	for (int value : {4, 9, 1, 7}) {
		heap.push_back(value);
		std::push_heap(heap.begin(), heap.end());
	}
	std::pop_heap(heap.begin(), heap.end());
	int largest = heap.back();
	heap.pop_back();
	std::vector<int> smallestFirst{5, 3, 8};
	std::make_heap(smallestFirst.begin(), smallestFirst.end(), std::greater<>());
	std::pop_heap(smallestFirst.begin(), smallestFirst.end(), std::greater<>());

	static constexpr auto table = std::to_array<uint16_t>({10, 20, 30});
	const auto values = std::to_array<uint8_t>({5, 10, 15});

	std::vector<int> colours{1, 2, 1, 3};
	size_t erased = std::erase(colours, 1);

	std::vector<int> same{7, 7, 7};
	bool allSame = std::adjacent_find(same.begin(), same.end(), std::not_equal_to<>()) == same.end();
	bool differ = std::not_equal_to<int>()(1, 2);

	constexpr uint32_t sum = SumOf(std::make_integer_sequence<uint32_t, 5>{});
	constexpr size_t three = std::integer_sequence<uint8_t, 1, 2, 3>::size();

	int failures = 0;
	if (largest != 9 || heap.front() != 7) ++failures;
	if (smallestFirst.back() != 3) ++failures;
	if (table.size() != 3 || table[2] != 30 || values[1] != 10) ++failures;
	if (erased != 2 || colours.size() != 2 || colours[0] != 2) ++failures;
	if (!allSame || !differ) ++failures;
	if (sum != 10 || three != 3) ++failures;
	return failures;
}
