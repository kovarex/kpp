// cppinput: `volatile static float f;` is a static local of the type volatile float, as `static volatile float f;` is
// (C++ lets the qualifier go before the specifiers): Unreal's UnrealMathTest.cpp `volatile static float ForceCompileFloat;`.
// Until 2026-12-20 the conversion's parse took the qualifier for the type's and lost at `static`, "expected declaration",
// and so did kpp's; both read it as `const static` was read already, the qualifier the type's.
#include <cstdio>

volatile static int counted = 2;
const volatile static int limit = 9;

int bump()
{
	volatile static float scale;
	volatile static int calls;
	scale = scale + 0.5f;
	calls = calls + 1;
	return calls;
}

int main()
{
	bump();
	int n = bump() + counted;
	printf("%d %d\n", n, limit);
	return n == 4 && limit == 9 ? 0 : 1;
}
