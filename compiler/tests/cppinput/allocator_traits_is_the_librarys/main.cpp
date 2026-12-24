// cppinput: C++'s allocator_traits (<memory>) is the library's AllocatorTraits, with C++'s member names, also through
// a header's using-declaration in another namespace: as Blender's abseil keeps arrays and tables over an allocator
// (container/fixed_array.h's AllocatorTraits alias of it with its allocate, construct, destroy and deallocate, and
// memory/memory.h's using-declaration of it in namespace absl, named with absl:: and its rebind_alloc).
// piecewise_construct_t is the library's PiecewiseConstruct_t.
#include <utility>
#include "memory.h"

template <typename T, typename A = std::allocator<T>>
class Fixed {
	using AllocatorTraits = std::allocator_traits<A>;

public:
	using value_type = typename AllocatorTraits::value_type;
	using pointer = typename AllocatorTraits::pointer;
	using size_type = typename AllocatorTraits::size_type;

	explicit Fixed(size_type n) : n_(n)
	{
		data_ = AllocatorTraits::allocate(alloc_, n);
		for (size_type i = 0; i < n; ++i) AllocatorTraits::construct(alloc_, data_ + i, value_type(i * 2));
	}
	~Fixed()
	{
		for (size_type i = 0; i < n_; ++i) AllocatorTraits::destroy(alloc_, data_ + i);
		AllocatorTraits::deallocate(alloc_, data_, n_);
	}
	value_type At(size_type i) const { return data_[i]; }
	static_assert(sizeof(value_type) == sizeof(T), "value_type is T");

private:
	A alloc_;
	pointer data_;
	size_type n_;
};

template <class Alloc>
using Rebound = typename absl::allocator_traits<Alloc>::template rebind_alloc<long>;

int Pick(std::piecewise_construct_t, int a) { return a; }

int main()
{
	int failures = 0;
	Fixed<int> f(4);
	if (f.At(3) != 6) ++failures;
	Rebound<std::allocator<char>> r;
	long *p = r.allocate(1);
	*p = 5;
	if (*p != 5) ++failures;
	r.deallocate(p, 1);
	if (Pick(std::piecewise_construct, 9) != 9) ++failures;
	return failures;
}
