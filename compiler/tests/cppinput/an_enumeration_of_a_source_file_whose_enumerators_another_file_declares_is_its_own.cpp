// cppinput: a source file's enumeration, one without a name too, whose enumerators have a name that another file declares
// in the same scope is its file's own, private, where no header declares it: C++ sees each in its translation unit only,
// kpp's top level holds both in one scope. (Unreal's CQTestConvertTests.cpp: `enum UnscopedEnumNoOperator { One = 1, Two =
// 2 };` beside PropertyPathHelpersTest.h's `enum EPropertyPathTestEnum : int { One, Two, Three, Four };`, whose uses took
// the other's One.) One whose enumerators no other file has stays the program's, and so does one a header declares.
int stepsSum();
int limitOf();

enum Count
{
	One = 11,
	Two = 12
};

enum
{
	Limit = 40,
	Three = 13
};

enum Color
{
	Red = 5,
	Green
};

enum Declared : int
{
	Four = 14
};

int main()
{
	int sum = One + Two + Three + Limit + Red + Green + Four;
	return sum == 101 && stepsSum() == 6 && limitOf() == 7 ? 0 : 1;
}
