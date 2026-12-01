// cppinput: C++'s default_sentinel_t and default_sentinel (<iterator>) are the library's DefaultSentinel and
// defaultSentinel: the end of a range whose iterator knows itself where the range ends, compared by the iterator's
// operator==. As OpenTTD's tile areas' iterators (OrthogonalTileArea::iterator's operator== taking a default_sentinel_t,
// the area's end() returning one), iterated by a range-for.
#include <cstdint>
#include <iterator>

class TileIterator {
public:
	TileIterator(uint32_t tile, uint32_t last) : tile(tile), last(last) {}

	uint32_t operator*() const { return this->tile; }

	TileIterator &operator++()
	{
		++this->tile;
		return *this;
	}

	bool operator==(const std::default_sentinel_t &) const { return this->tile > this->last; }

private:
	uint32_t tile;
	uint32_t last;
};

class Row {
public:
	Row(uint32_t first, uint32_t count) : first(first), count(count) {}

	TileIterator begin() const { return TileIterator(this->first, this->first + this->count - 1); }
	std::default_sentinel_t end() const { return std::default_sentinel_t(); }

private:
	uint32_t first;
	uint32_t count;
};

int main()
{
	uint32_t sum = 0;
	for (uint32_t tile : Row(10, 3)) sum += tile;
	TileIterator it = Row(4, 2).begin();
	int steps = 0;
	while (it != std::default_sentinel) {
		++it;
		++steps;
	}
	int failures = 0;
	if (sum != 33) ++failures;
	if (steps != 2) ++failures;
	if (!(std::default_sentinel == it)) ++failures;
	return failures;
}
