#include "record.h"

int run_method(const METHOD *method, int value)
{
  LAYER *layer = method->create(value);
  LAYER *out = layer;
  return method->get(layer, &out) + method->release(out);
}
