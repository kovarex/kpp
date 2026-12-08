#include "data.h"

/* (a typedef of the name decode.c defines too, of three members) */
typedef struct
{
  int success;
  uint32_t test_uint32;
  uint32_t test_zuint32;
} UINT32_DATA;

static UINT32_DATA encode_data[] = { { 0xff, -1, 1 }, { 0xff, 1, -1 } };

uint32_t encode_value(int index)
{
  return index == 0 ? encode_data[0].test_uint32 : encode_data[1].test_zuint32;
}
