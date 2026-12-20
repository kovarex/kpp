// cppinput: a function declared in a block is the function of that name of the namespace around it, as in C++, defined
// in this file or another: Unreal's UObjectArray.cpp declares `AUTORTFM_DISABLE void OnDisregardForGCSetDisabled(int32
// NumObjects);` in FUObjectArray::CloseDisregardForGC, and GarbageCollection.cpp defines it. kpp sees the function from
// every body, so the declaration goes, as an extern one's does. Until 2026-12-20 it moved before the function around it,
// a private function of the file: beside the definition below, "declared without private here and private there"; with
// the definition in another file, a private function that nothing defined. One that the program declares nowhere else
// still moves (function_declared_in_a_body).
#include <cstdio>

#define AUTORTFM_DISABLE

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
		int collectedHere(int);
		return collectedHere(n);
	}
}
} // namespace gc

void ObjectArray::close(int count)
{
	{
		AUTORTFM_DISABLE void onDisregardSetDisabled(int objects);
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
	printf("%d %d %d\n", disabled, seen, collected);
	return disabled == 5 && seen == 6 && collected == 6 ? 0 : 1;
}
