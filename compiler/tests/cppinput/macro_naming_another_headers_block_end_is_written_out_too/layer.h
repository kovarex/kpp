// Another header's names for them (Blender's BKE_layer.hh, `#define FOREACH_SELECTED_BASE_END ITER_END`).
#pragma once
#include "iterator.h"

void layer_begin(Iterator *iter, int end);
void layer_next(Iterator *iter);

#define FOREACH_LAYER_BEGIN(_end, _instance) ITER_BEGIN (layer_begin, layer_next, _end, _instance)

#define FOREACH_LAYER_END ITER_END
