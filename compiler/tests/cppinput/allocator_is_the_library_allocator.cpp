// cppinput: C++'s allocator (<memory>) is the library's Allocator: allocate(n) and deallocate(p, n) of n objects'
// storage. As OpenTTD's pools and script allocator keep memory of their own (core/pool_type.hpp's
// `std::allocator<uint8_t> allocator{};` member and `this->allocator.allocate(size)`, script_object.hpp's
// ScriptStdAllocator calling `std::allocator<T>{}.allocate(n)`); a container's allocator argument still goes
// (`std::vector<int, std::allocator<int>>`, the library's containers taking none).
#include <cstdint>
#include <memory>
#include <vector>

template <typename T>
struct CountingAllocator {
	using value_type = T;

	T *allocate(std::size_t n) { return std::allocator<T>{}.allocate(n); }
	void deallocate(T *mem, std::size_t n) { std::allocator<T>{}.deallocate(mem, n); }
};

class Pool {
public:
	uint8_t *Get(size_t size) { return this->allocator.allocate(size); }
	void Free(uint8_t *p, size_t size) { this->allocator.deallocate(p, size); }

private:
	std::allocator<uint8_t> allocator{};
};

int main()
{
	int failures = 0;
	Pool pool;
	uint8_t *p = pool.Get(16);
	p[15] = 3;
	if (p[15] != 3) ++failures;
	pool.Free(p, 16);
	CountingAllocator<int> counting;
	int *q = counting.allocate(4);
	q[3] = 9;
	if (q[3] != 9) ++failures;
	counting.deallocate(q, 4);
	std::vector<int, std::allocator<int>> values{1, 2, 3};
	if (values.size() != 3) ++failures;
	return failures;
}
