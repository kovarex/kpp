// cppinput: MSVC's __FUNCTION__ is the function's qualified name and its __func__, as Clang's and GCC's, the function's
// own (the conversion's platform without --convert-platform is Windows, with MSVC's predefines). The conversion wrote
// __FUNCTION__'s qualified name for __func__ too ("blender::Box::own").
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
	const char *show() const { return __FUNCTION__; }
	const char *own() const { return __func__; }
};

const char *run() { return __FUNCTION__; }
const char *runOwn() { return __func__; }

}

int main()
{
	using namespace blender;
	Box box;
	return same(box.show(), "blender::Box::show") && same(box.own(), "own") && same(run(), "blender::run") && same(runOwn(), "runOwn") ? 0 : 1;
}
