// table.h: a header that takes its size and its text from the file that includes it.
#pragma once

struct Table
{
  int values[TABLE_SIZE] = {};
  int size() const { return TABLE_SIZE; }
  int textSize() const { return int(sizeof(TABLE_TEXT)); }
};
