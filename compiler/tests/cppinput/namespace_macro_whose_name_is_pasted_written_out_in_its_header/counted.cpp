#include "lib.h"

LIB_NAMESPACE_BEGIN

int counted(const Counter& counter)
{
    return counter.value + 1;
}

LIB_NAMESPACE_END
