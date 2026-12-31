// cppinput: `max(c.r, max(c.g, c.b))` below a `using namespace std;`, where another file of the program has a global max of two Points:
// C++ never reads that one here, so the inner call says nothing of Points, and the outer one is the library's too. Until 2026-12-31 the
// outer call stayed bare, "'max' is not declared", as the class of the function that kpp finds by the name alone seemed to bring one.
#pragma once
struct Point { float x, y; };
static inline Point max(const Point& a, const Point& b) { return {a.x > b.x ? a.x : b.x, a.y > b.y ? a.y : b.y}; }
