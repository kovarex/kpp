#include "types.h"

/* (a struct of the tag encoder.c defines too, whose user_fn takes a DECODER*) */
struct do_one_data_st
{
  void (*user_fn)(DECODER *decoder, void *arg);
  void *user_arg;
};

static void do_one(void *method, void *arg)
{
  struct do_one_data_st *data = arg;

  data->user_fn(method, data->user_arg);
}

int decoder_run(void (*fn)(DECODER *, void *), DECODER *d)
{
  int count = 0;
  struct do_one_data_st data = {fn, &count};
  do_one(d, &data);
  return count;
}
