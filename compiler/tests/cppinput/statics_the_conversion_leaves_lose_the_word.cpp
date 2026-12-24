// cppinput: a declaration at namespace scope is never static in kpp (design.md 15, kovarex 2026-12-05): a source file's
// own static is written private, at the global namespace's scope and in a named namespace's (re2's, global there until
// 2026-12-13, when kpp had private at a file's top level only), and a `static` the conversion leaves goes in its last
// pass, the name global as kpp took it while the word was allowed there and ignored: one a macro's use writes
// (OpenTTD's AIRPORT_GENERIC), and a function template's whose header has a default argument, written private beside
// its `static` (dropStatic stopped at the header's `=`). Each was "a namespace's declaration is not static" or "a
// top-level declaration is not static" in kpp.
namespace util
{
static int twice(int x) { return 2 * x; }
static const int LIMIT = 4;
}

#define DEFINE_TABLE(name_, value_) static const int _table_##name_ = value_;
DEFINE_TABLE(small, 3)

template <typename T, typename Scale = int>
static T scaled(T x, Scale scale = 2) { return x * scale; }

static int own(int x) { return x + 1; }

int main()
{
	if (util::twice(util::LIMIT) != 8 || _table_small != 3 || scaled(5) != 10 || own(1) != 2)
		return 1;
	return 0;
}
