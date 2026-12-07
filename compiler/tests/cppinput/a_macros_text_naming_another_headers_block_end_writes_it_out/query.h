// Another header's iteration, a block around the other's (Blender's DEG_depsgraph_query.hh: DEG_OBJECT_ITER_BEGIN opens
// a block and calls ITER_BEGIN, `#define DEG_OBJECT_ITER_END ITER_END; } ((void)0)`).
#pragma once
#include "iterator.h"

struct Settings
{
  int count;
  int offset;
};

void objects_begin(Iterator *iter, int end);
void objects_next(Iterator *iter);

#define OBJECT_ITER_BEGIN(settings_, instance_) \
  { \
    Settings data_ = *(settings_); \
    ITER_BEGIN (objects_begin, objects_next, data_.count, instance_)

#define OBJECT_ITER_END \
  ITER_END; \
  } \
  ((void)0)
