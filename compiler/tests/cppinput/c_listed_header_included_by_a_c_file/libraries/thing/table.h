#ifndef TABLE_H
#define TABLE_H

typedef struct Table Table;

Table *table_create(int size);
int table_size(const Table *table);
void table_destroy(Table *table);

static inline int table_twice(int x)
{
  return 2 * x;
}

#endif
