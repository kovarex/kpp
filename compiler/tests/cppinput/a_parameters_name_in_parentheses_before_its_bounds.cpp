// cppinput: a declarator's name in parentheses before its bounds, `FVector4f(Transform)[3]`, is its name and bounds, as in
// C++, where the parentheses change nothing: an array of three, a parameter of Unreal's StaticMeshResources.h
// SetInstanceTransformInternal (`inline void SetInstanceTransformInternal(int32 InstanceIndex, FVector4f(Transform)[3])
// const`). Until 2026-12-20 the conversion's parse took the parameters for a variable's arguments and lost at `const`,
// "expected ';' after declaration", and kpp's lost at the parentheses, "expected ')' after parameters"; both read them as
// C++ does.
#include <cstdio>

struct Vector4
{
	float x, y;
};

struct Buffer
{
	float sum;
	template <typename T> void set(int index, Vector4(Transform)[3]) { sum = index + Transform[0].x + Transform[2].y; }
	float total(const Vector4(Rows)[2][2], int n) const { return Rows[1][1].x * n + sum; }
};

static float first(Vector4(Pair)[2]) { return Pair[0].x + Pair[1].x; }

int main()
{
	Vector4 v[3] = {{1, 2}, {3, 4}, {5, 6}};
	Vector4 grid[2][2] = {{{1, 1}, {2, 2}}, {{3, 3}, {4, 4}}};
	Buffer b{0};
	b.set<int>(1, v);
	float r = b.total(grid, 2) + first(v);
	printf("%g\n", (double)r);
	return r == 20 ? 0 : 1;
}
