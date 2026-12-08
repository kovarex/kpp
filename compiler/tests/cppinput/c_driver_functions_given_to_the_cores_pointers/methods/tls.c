#include <stdlib.h>
#include "local.h"

int tls_release(LAYER *layer)
{
  return layer->a;
}

static int tls_get(LAYER *layer, LAYER **out)
{
  LAYER *copy = malloc(sizeof(*copy));
  copy->a = layer->a + 1;
  *out = copy;
  return 1;
}

static LAYER *tls_new(int a)
{
  LAYER *layer = malloc(sizeof(*layer));
  layer->a = a;
  return layer;
}

const METHOD tls_method = {tls_new, tls_release, tls_get};
