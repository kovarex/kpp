#include "words.h"

// (a type of this file's by the name that the sorts' header has as a macro)
typedef bool (*CompareFn)(int, int);

static bool descending(int a, int b)
{
  return a > b;
}

static int first(const int *values, int count, CompareFn before)
{
  int found = values[0];
  for (int i = 1; i < count; i++) {
    if (before(values[i], found)) {
      found = values[i];
    }
  }
  return found;
}

// This file's sort: links compared by the member that SORT_DATA names, a pointer to their data. The function that the
// header defines as SORT_FUNC is sort_entries, where a constant `SORT_FUNC = sort_entries` stood beside a function SORT_FUNC
// until 2026-12-22.
struct Entry {
  Entry *next;
  void *data;
};

#define SORT_LINK Entry
#define SORT_DATA data
#define SORT_FUNC sort_entries
#include "sort_impl.h"
#undef SORT_FUNC
#undef SORT_DATA
#undef SORT_LINK

static int compareInts(const void *a, const void *b)
{
  return *static_cast<const int *>(a) - *static_cast<const int *>(b);
}

int main()
{
  Word pear = {nullptr, "pear"}, fig = {&pear, "fig"}, apple = {&fig, "apple"}, plum = {&apple, "plum"};
  Word *words = sortedWords(&plum);
  if (words != &apple || words->next != &fig || words->next->next != &pear || words->next->next->next != &plum || plum.next)
    return 1;

  Number three = {nullptr, 3}, one = {&three, 1}, two = {&one, 2};
  Number *numbers = sortedNumbers(&two);
  if (numbers != &one || numbers->next != &two || numbers->next->next != &three || three.next)
    return 2;

  Item second = {nullptr, 2, "b"}, first_ = {&second, 1, "c"}, third = {&first_, 3, "a"};
  Item *items = sortedItems(&third, false);
  if (items != &first_ || items->next != &second || items->next->next != &third || third.next)
    return 5;
  items = sortedItems(items, true);
  if (items != &third || items->next != &second || items->next->next != &first_ || first_.next)
    return 6;

  int values[] = {5, 9, 7};
  if (first(values, 3, descending) != 9)
    return 3;
  Entry a = {nullptr, &values[0]}, b = {&a, &values[1]}, c = {&b, &values[2]};
  Entry *entries = sort_entries(&c, compareInts);
  return entries == &a && a.next == &c && c.next == &b && !b.next ? 0 : 4;
}
