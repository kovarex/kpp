// Two sorts of one type of link: the header's MAX_LINKS has one text in both, which the conversion wrote as two constants
// of one name, "declared here and at", until 2026-12-22.
#include "words.h"

#define SORT_LINK Item

#define SORT_FUNC sort_items
#include "sort_impl.h"
#undef SORT_FUNC

#define SORT_DATA name
#define SORT_FUNC sort_items_by_name
#include "sort_impl.h"
#undef SORT_FUNC
#undef SORT_DATA

#undef SORT_LINK

static int compareItems(const void *a, const void *b)
{
  return static_cast<const Item *>(a)->value - static_cast<const Item *>(b)->value;
}

Item *sortedItems(Item *items, bool byName)
{
  return byName ? sort_items_by_name(items, compareText) : sort_items(items, compareItems);
}
