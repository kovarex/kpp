// cppinput: a `<` whose right side a macro's argument shifts (monocypher-ed25519.cpp's `#define FOR(i, min, max) for
// (size_t i = min; i < max; i++)` used as `FOR (i, 0, message_size >> 7)`): kpp reads `i < message_size >> 7` two ways
// (design.md 22), so the expansion has that side in parentheses, as the file's own code gets it; `->`, `::` and a
// shift inside parentheses keep the side whole, and `>>=` is no shift.
#include <cstddef>

#define FOR(i, min, max) for (size_t i = min; i < max; i++)
#define BELOW(a, b) (a < b)

struct Buffer
{
	size_t size;
};

namespace limits
{
constexpr size_t blockBits = 7;
}

int main()
{
	size_t size = 1024;
	size_t blocks = 0;
	FOR (i, 0, size >> 7) {
		blocks++;
	}
	Buffer buffer{256};
	Buffer* view = &buffer;
	size_t halves = 0;
	FOR (i, 0, view->size >> limits::blockBits)
		halves++;
	size_t shifted = 64;
	shifted >>= 1;
	bool below = BELOW(shifted, size >> 4) && !BELOW(size >> 4, (shifted >> 1));
	return blocks == 8 && halves == 2 && below ? 0 : 1;
}
