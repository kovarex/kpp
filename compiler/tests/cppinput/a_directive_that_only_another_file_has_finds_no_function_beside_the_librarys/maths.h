// cppinput: `max(a, b)` below a block's `using namespace lib;` and a `using namespace std;`, where a header that this file does not read has
// a `using namespace maths;` in lib: C++ finds the library's max alone. Until 2026-12-31 the call had lib::maths' max beside it, by two
// using-declarations in its block, an ambiguous call, and before that it called that one, silently.
#pragma once
namespace lib::maths
{
template<typename T> inline T max(const T& a, const T& b) { return (a > b ? a : b) * 10; }
}
