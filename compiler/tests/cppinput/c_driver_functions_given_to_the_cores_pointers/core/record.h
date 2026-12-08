#ifndef RECORD_H
#define RECORD_H

/* (the core's struct, which each driver completes, as recordmethod.h's `typedef struct ossl_record_layer_st
   OSSL_RECORD_LAYER;`, and the core's table of the drivers' functions, OSSL_RECORD_METHOD) */
typedef struct layer_st LAYER;
typedef struct method_st
{
  LAYER *(*create)(int value);
  int (*release)(LAYER *layer);
  int (*get)(LAYER *layer, LAYER **out);
} METHOD;

int run_method(const METHOD *method, int value);

#endif
