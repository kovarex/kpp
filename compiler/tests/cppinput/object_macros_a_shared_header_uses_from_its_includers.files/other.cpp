/* Another source file reaching pool.h, through user.h. */
#include "stdafx.h"
#include "user.h"

int otherValue()
{
  Holder holder;
  holder.value = 9;
  return holder.value;
}
