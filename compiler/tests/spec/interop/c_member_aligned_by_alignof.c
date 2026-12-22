/* The C side of interop/c_member_aligned_by_alignof.kpp: what C says of the header's structs. */
#include <stddef.h>
#include "c_member_aligned_by_alignof.h"
int spec_layout(int which)
{
  switch (which)
  {
    case 0: return (int)sizeof(struct SpecCounter);
    case 1: return (int)offsetof(struct SpecCounter, count);
    case 2: return (int)sizeof(struct SpecPair);
    default: return (int)offsetof(struct SpecPair, name);
  }
}
