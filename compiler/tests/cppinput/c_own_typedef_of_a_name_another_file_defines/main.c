/* A typedef of a name that two files define, each its own: OpenSSL's asn1_encode_test.c and asn1_decode_test.c each
   define `typedef struct { ... } ASN1_UINT32_DATA;`, the first's of three members (an ASN1_BOOLEAN and two uint32_t),
   the second's of one (a uint32_t). kpp's parse has one scope for the program, and took one of them for both files
   (C's translation unit has its own): asn1_encode_test.c's braces `{ 0xff, -1, 1 }` were read with asn1_decode_test.c's
   members, whose -1 for the uint32_t member got none of the casts C's conversion asks for, which kpp's brace
   initialization refuses. The struct of such a typedef takes its name, and the conversion reads braces with the file's
   own struct of the name: each -1 is cast, `(uint32_t)(-1)`. */
#include "data.h"

int main(void)
{
  if (decode_first() != 0xffffffffu)
    return 1;
  if (encode_value(0) != 0xffffffffu || encode_value(1) != 0xffffffffu)
    return 2;
  return 0;
}
