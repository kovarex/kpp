#include <stdlib.h>
#include "table.h"

struct Table
{
  int size;
};

Table *table_create(int size)
{
  Table *table = (Table *)malloc(sizeof(Table));
  table->size = size;
  return table;
}

int table_size(const Table *table)
{
  return table->size;
}

void table_destroy(Table *table)
{
  free(table);
}
