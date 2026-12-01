/* A header two source files include, after stdafx.h. */
#pragma once
#include "pool.h"

struct EMPTY_BASES Holder : PoolID<int>
{
};
