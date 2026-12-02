#include "item.h"

/* (equal where the keys differ: this file's own, which main's comparisons never call) */
static bool operator==(const Item &item, const Tag &tag)
{
	return item.key != tag.key;
}

bool OtherEqual(const Item &item, const Tag &tag)
{
	return item == tag;
}
