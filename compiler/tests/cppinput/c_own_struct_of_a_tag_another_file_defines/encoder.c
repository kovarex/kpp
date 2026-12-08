#include "types.h"

struct do_one_data_st
{
  void (*user_fn)(ENCODER *encoder, void *arg);
  void *user_arg;
};

static void do_one(void *method, void *arg)
{
  struct do_one_data_st *data = arg;

  data->user_fn(method, data->user_arg);
}

int encoder_run(void (*fn)(ENCODER *, void *), ENCODER *e)
{
  int count = 0;
  struct do_one_data_st data = {fn, &count};
  do_one(e, &data);
  return count;
}
