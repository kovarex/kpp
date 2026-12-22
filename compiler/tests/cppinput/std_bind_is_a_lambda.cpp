// std::bind(f, args...) is a lambda, since kpp's library has no std::bind: the callable and the bound arguments are
// copied where the bind is, each a capture of its own, and given to the callable as lvalues by std::invoke, a call's
// arguments in place of std::placeholders::_1, _2, ..., and a call's arguments no placeholder names are not used, as
// bind does (OpenTTD's gfxinit.cpp: `QueueOnMainThread(std::bind(&RealChangeBlitter, replacement_blitter.name))`; it
// was "'std::bind' is not declared"). A bind of another bind, of std::ref or std::cref stays as written. The arguments
// that a pack expansion gives are a pack of captures (audaspace's ThreadPool::enqueue).
#include <functional>
#include <string>
#include <string_view>

static std::string _changed;

static void Change(std::string_view name) { _changed = std::string(name); }
static int Digits(int a, int b, int c) { return a * 100 + b * 10 + c; }

struct Counter {
	int total = 0;
	int Add(int x) { this->total += x; return this->total; }
};

template <class T, class... Args> static auto Later(T &&t, Args &&...args)
{
	return std::bind(std::forward<T>(t), std::forward<Args>(args)..., std::placeholders::_1);
}

int main()
{
	std::string name = "32bpp-anim";
	std::function<void()> queued = std::bind(&Change, std::string_view{name});
	queued();
	auto digits = std::bind(Digits, 1, std::placeholders::_2, std::placeholders::_1);
	Counter counter;
	auto add = std::bind(&Counter::Add, &counter, std::placeholders::_1);
	add(5);
	add(7, 99);
	auto second = std::bind(Digits, 4, 5, std::placeholders::_2);
	if (Later(Digits, 7, 8)(9) != 789 || Later(&Counter::Add, &counter)(0) != 12) return 2;
	return _changed == "32bpp-anim" && digits(3, 2) == 123 && counter.total == 12 && second(8, 6) == 456 ? 0 : 1;
}
