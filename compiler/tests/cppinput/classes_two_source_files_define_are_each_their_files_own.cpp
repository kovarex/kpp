// cppinput: a source file's class (or enumeration) at a namespace's scope that another source file defines too, of the
// same name in the same namespace (an inline namespace's names its enclosing one's), and no header declares, is its
// file's own, private: C++ keeps each in its translation unit, kpp's top level holds both in one scope, where each
// file's use of the name was ambiguous (Blender's sculpt brushes: multiplane_scrape.cc's `struct LocalData` in namespace
// brushes beside 24 other brushes' own, each in an inline namespace of its file). A class a header declares stays the
// program's, its definition in a source file the header's.
#include "brushes.h"

namespace sculpt::brushes
{
	inline namespace draw_cc
	{
		struct LocalData
		{
			int x = 1;
		};

		enum class Mode
		{
			Add,
			Subtract
		};

		static int calc(LocalData& data, Mode mode)
		{
			return mode == Mode::Add ? data.x : -data.x;
		}
	}

	struct Shared
	{
		int value = 4;
	};

	int doDraw()
	{
		LocalData data;
		return calc(data, Mode::Add);
	}

	int sharedValue(const Shared& shared)
	{
		return shared.value;
	}
}

int main()
{
	sculpt::brushes::Shared shared;
	return sculpt::brushes::doDraw() + sculpt::brushes::doScrape() + sculpt::brushes::sharedValue(shared) == 1 + 3 + 4 ? 0 : 1;
}
