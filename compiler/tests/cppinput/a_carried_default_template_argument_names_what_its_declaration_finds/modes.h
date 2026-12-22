// cppinput: a default template argument that a declaration gives, carried to the definition outside of its namespace, names
// what C++ finds where the declaration is. Unreal's UVUnwrapMeshUtil.h declares such functions, defined in the .cpp file
// after a using-directive. Until 2026-12-22 the argument was carried as it is written: "not declared", or a global one's
// of the name, silently.
#pragma once

enum class Mode { Slow = 1, Fast = 2 };
struct Tag { static const int value = 1; };

namespace geo
{
	enum class Mode { Slow = 10, Fast = 20 };
	struct Tag { static const int value = 100; };
	template <typename T> struct Twice { static const int value = 2 * T::value; };

	namespace mesh
	{
		struct Own { static const int value = 1000; };

		template <Mode M = Mode::Fast> int speed(int n);
		template <typename T = Tag> int tagged();
		template <typename T, typename U = Twice<T>, typename V = Own> int sum();
		template <typename T = Tag> struct Holder;
	}
}
