#include "data.h"

/* (a typedef of the name encode.c defines too, of one member) */
typedef struct
{
  uint32_t test_uint32;
} UINT32_DATA;

static UINT32_DATA decode_data[] = { { -1 }, { 7 } };

uint32_t decode_first(void)
{
  return decode_data[0].test_uint32;
}
