#include <stdlib.h>
#include "../core/record.h"

struct layer_st
{
  long b;
};

static int quic_release(LAYER *layer)
{
  return (int)layer->b;
}

static int quic_get(LAYER *layer, LAYER **out)
{
  *out = layer;
  return 2;
}

static LAYER *quic_new(int b)
{
  LAYER *layer = malloc(sizeof(*layer));
  layer->b = b;
  return layer;
}

const METHOD quic_method = {quic_new, quic_release, quic_get};
