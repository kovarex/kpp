// cppinput: __func__ is the function's own name, unqualified, and GCC's and Clang's __FUNCTION__ is the same: `run` in
// `void blender::run()`, `show` in the member Box::show, `Box` in its constructor, `operator==`, `operator int`, a
// template's without its arguments, and `operator()` in a lambda's body. The conversion wrote MSVC's __FUNCTION__ for
// both on every platform, the qualified name of the function around the use (a lambda's too: "blender::run"), so
// Blender's 1,040 files with __func__ printed other texts than its C++ build in their reports and logs, silently.
namespace blender {

bool same(const char *a, const char *b)
{
	int n = 0;
	while (a[n] != 0 && a[n] == b[n])
		++n;
	return a[n] == b[n];
}

struct Box
{
	const char *made;
	Box() : made(__func__) {}
	const char *show() const { return __func__; }
	bool operator==(const Box &) const { return same(__func__, "operator=="); }
	operator int() const { return same(__func__, "operator int") ? 5 : 0; }
	explicit operator const unsigned  *() const
	{
		static const unsigned length = sizeof(__func__);
		return &length;
	}
};

const char *run() { return __func__; }
const char *gnu() { return __FUNCTION__; }

const char *inLambda()
{
	auto name = []() { return __func__; };
	return name();
}

template<typename T> const char *tmpl(T) { return __func__; }

}

int main()
{
	using namespace blender;
	Box box;
	bool all = same(box.made, "Box") && same(box.show(), "show") && box == box && same(run(), "run") && same(gnu(), "gnu") &&
	           same(inLambda(), "operator()") && same(tmpl(1), "tmpl") && same(__func__, "main") && box + 1 == 6 &&
	           *static_cast<const unsigned *>(box) >= sizeof("operator const unsigned*");
	return all ? 0 : 1;
}
