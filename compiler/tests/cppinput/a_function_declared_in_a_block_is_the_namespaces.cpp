// cppinput: a function declared in a block is the function of that name of the namespace around it, as in C++, defined
// in this file or another: Unreal's UObjectArray.cpp declares `AUTORTFM_DISABLE void OnDisregardForGCSetDisabled(int32
// NumObjects);` in FUObjectArray::CloseDisregardForGC, and GarbageCollection.cpp defines it. kpp sees the function from
// every body, so the declaration goes, as an extern one's does. Until 2026-12-20 it moved before the function around it,
// a private function of the file: beside the definition below, "declared without private here and private there"; with
// the definition in another file, a private function that nothing defined. One that the program declares nowhere else
// still moves (function_declared_in_a_body). Until 2026-12-21 one whose first parameter's type was a name, `int32 NumObjects`,
// was a variable to the parse, "expected ')' (at 'NumObjects')". A local built from an exclusive or, `Mask right(up ^ dir);`
// (Unreal's ReflectionEnvironmentCapture.cpp `FVector vRight(vUp ^ vDir);`), stays a variable: `up ^` is no type there.
#include <cstdio>
#include "types.h"

#define AUTORTFM_DISABLE

struct Mask
{
	int bits;
	Mask(int b) : bits(b) {}
	Mask operator^(const Mask& other) const { return Mask(bits ^ other.bits); }
};

int seen = 0;
int disabled = 0;

struct ObjectArray
{
	void close(int count);
};

namespace gc
{
int collect(int n)
{
	{
		int collectedHere(Count count, int32);
		return collectedHere(Count{n}, 1);
	}
}
} // namespace gc

void ObjectArray::close(int count)
{
	{
		AUTORTFM_DISABLE void onDisregardSetDisabled(int32 objects);
		void noteSeen(int);
		onDisregardSetDisabled(count);
		noteSeen(count + 1);
	}
}

void noteSeen(int count) { seen = count; }

int main()
{
	ObjectArray array;
	array.close(5);
	int collected = gc::collect(3);
	Mask up(6), dir(3);
	Mask right(up ^ dir);
	printf("%d %d %d %d\n", disabled, seen, collected, right.bits);
	return disabled == 5 && seen == 6 && collected == 7 && right.bits == 5 ? 0 : 1;
}
