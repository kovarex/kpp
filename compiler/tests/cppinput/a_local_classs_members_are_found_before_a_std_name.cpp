// cppinput: a local class's members are found in the class before a library name that a using-directive finds, and so
// are its member functions' parameters and locals: Blender's shader_tool attribute.cc declares `struct ArgCount { int
// start, size; int last() const { return start + size - 1; } };` in a function under `using namespace std;`, and
// union.cc `struct Member { string type, name; size_t offset, size; ... };`. Until 2026-12-20 none of them was known to
// the converter, which wrote `i32 start, std::size;` and `this->start + std::size - 1` (12 errors of kpp's check of
// Blender), and `std::size` for a parameter or local named size of a local class's member function.
#include <cstddef>
#include <vector>

namespace shader
{
	using namespace std;

	int lastArgument()
	{
		struct ArgCount
		{
			int start, size;

			int last() const { return start + size - 1; }
		};
		ArgCount count{3, 4};
		return count.last();
	}

	size_t sumOfMembers()
	{
		struct Member
		{
			size_t offset, size;
			bool flag;

			size_t end() const { return offset + size; }
		};
		struct Single
		{
			size_t size;

			size_t twice() const { return size * 2; }
		};
		vector<Member> members;
		size_t size = 4;
		members.push_back(Member{1, size, false});
		Single single{3};
		return members[0].end() + members[0].size + single.twice();
	}

	size_t localMethods()
	{
		struct Grow
		{
			size_t base;

			size_t by(size_t size) const { return base + size; }
			size_t twice() const
			{
				size_t size = base * 2;
				return size;
			}
		};
		Grow grow{3};
		return grow.by(2) + grow.twice();
	}
}

int main()
{
	int failures = 0;
	if (shader::lastArgument() != 6) ++failures;
	if (shader::sumOfMembers() != 15) ++failures;
	if (shader::localMethods() != 11) ++failures;
	std::vector<int> v = {1, 2};
	if (size(v) != 2) ++failures;
	return failures;
}
