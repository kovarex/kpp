/* A struct of a tag that two files define, each its own: OpenSSL's decoder_meth.c, encoder_meth.c and store_meth.c
   each define a struct do_one_data_st, whose user_fn takes an OSSL_DECODER*, an OSSL_ENCODER* and an
   OSSL_STORE_LOADER*. kpp's parse has one scope for the program, and took one of them for all three files (C's
   translation unit has its own): encoder_meth.c's `data->user_fn(method, data->user_arg)` of a void* method was cast to
   decoder_meth.c's OSSL_DECODER*, which encoder_meth.c's user_fn does not take (until 2026-12-08). The conversion reads
   the members of the file's own struct of the tag. */
#include "types.h"

static void count_decoder(DECODER *d, void *arg)
{
  *(int *)arg += d->d;
}

static void count_encoder(ENCODER *e, void *arg)
{
  *(int *)arg += e->e;
}

int main(void)
{
  DECODER d = {3};
  ENCODER e = {4};
  return decoder_run(count_decoder, &d) == 3 && encoder_run(count_encoder, &e) == 4 ? 0 : 1;
}
