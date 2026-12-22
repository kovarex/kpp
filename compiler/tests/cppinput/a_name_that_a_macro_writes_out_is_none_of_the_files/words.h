#pragma once

struct Word {
  Word *next;
  const char *text;
};

struct Number {
  Number *next;
  int value;
};

struct Item {
  Item *next;
  int value;
  const char *name;
};

Word *sortedWords(Word *words);
Number *sortedNumbers(Number *numbers);
Item *sortedItems(Item *items, bool byName);
int compareText(const void *a, const void *b);
