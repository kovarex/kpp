#pragma once

#include "count.h"

#define NEXT_ID NEXT_ID_FROM(0)
#define FIRST_FREE_ID NEXT_ID
#define NEXT_ID_LIMIT(size) ((size) * 2)
#define ID_LIMIT NEXT_ID_LIMIT(16)
