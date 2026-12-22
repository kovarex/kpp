// Two sorts of one header in one file, and another file's of its own (main.cpp), each with names of its own that macros
// write out: `CompareFn` is sort_words_CompareFn here, sort_numbers_CompareFn below. Until 2026-12-22 the conversion took
// the typedef's name as the file's, another file's CompareFn beside it, and renamed it before it wrote the macro out
// (`CompareFnOfWords`, declared twice); and the member that SORT_DATA names, after `->` in SORT_ARG's text, stayed
// `(node)->SORT_DATA`, no member of the link.
#include "words.h"

#define SORT_LINK Word
#define SORT_DATA text
#define SORT_FUNC sort_words
#include "sort_impl.h"
#undef SORT_FUNC
#undef SORT_DATA
#undef SORT_LINK

#define SORT_LINK Number
#define SORT_FUNC sort_numbers
#include "sort_impl.h"
#undef SORT_FUNC
#undef SORT_LINK

int compareText(const void *a, const void *b)
{
  const char *left = static_cast<const char *>(a), *right = static_cast<const char *>(b);
  while (*left && *left == *right) {
    ++left;
    ++right;
  }
  return *left - *right;
}

static int compareNumbers(const void *a, const void *b)
{
  return static_cast<const Number *>(a)->value - static_cast<const Number *>(b)->value;
}

Word *sortedWords(Word *words)
{
  return sort_words(words, compareText);
}

Number *sortedNumbers(Number *numbers)
{
  return sort_numbers(numbers, compareNumbers);
}
