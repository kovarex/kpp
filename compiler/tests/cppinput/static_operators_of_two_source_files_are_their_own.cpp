// A source file's `static` operator function is `private`, as its other statics are (design.md 15): a candidate for
// its file's operators only, as C++ has it in its translation unit only. Until 2026-12-02 its `static` stayed, and
// kpp's top level takes no `static`, so it was global: another file's two of the same parameters clashed, and a file
// that C++ compiles without it took it as a candidate. OpenTTD's script_priorityqueue.cpp declares `static bool
// operator==(const ScriptPriorityQueue::PriorityItem &lhs, const HSQOBJECT &rhs)`, which window.cpp's `WindowNumber ==
// WindowNumber` reached through WindowNumber's conversion template: "the operator == on WindowNumber and WindowNumber
// is ambiguous", 6 times, and the template's instances for the operator's two classes, 2 errors more.
#include "item.h"

static bool operator==(const Item &item, const Tag &tag)
{
	return item.key == tag.key;
}

int main()
{
	if (!(Item{3} == Tag{3}) || Item{3} == Tag{4})
		return 1;
	return OtherEqual(Item{3}, Tag{4}) && !OtherEqual(Item{3}, Tag{3}) ? 0 : 2;
}
