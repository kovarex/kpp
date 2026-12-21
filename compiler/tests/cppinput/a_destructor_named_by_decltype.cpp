// cppinput: a destructor called by the type decltype gives, `p->~decltype(Graph)()`: UE::UAF's shared data destroys the
// members a macro names so (67 of Lyra's; until 2026-12-21 "expected member name (at '~')").
#include <cstddef>
#include <new>

struct Counted
{
	static int alive;
	Counted() { ++alive; }
	~Counted() { --alive; }
};
int Counted::alive = 0;

#define SHARED_MEMBERS(Member) \
	Member(Graph) \
	Member(Number)

struct Shared
{
	Counted Graph;
	int Number;

#define BUILD(Name) new (static_cast<char*>(at) + offsetof(Shared, Name)) decltype(Name)();
#define DESTROY(Name) reinterpret_cast<decltype(Name)*>(static_cast<char*>(at) + offsetof(Shared, Name))->~decltype(Name)();
	static void build(void* at) { SHARED_MEMBERS(BUILD) }
	static void destroy(void* at) { SHARED_MEMBERS(DESTROY) }
};

int main()
{
	alignas(Shared) char space[sizeof(Shared)];
	Shared::build(space);
	int built = Counted::alive;
	Shared::destroy(space);
	return built == 1 && Counted::alive == 0 ? 0 : 1;
}
