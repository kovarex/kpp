#ifndef TYPES_H
#define TYPES_H

typedef struct decoder_st DECODER;
typedef struct encoder_st ENCODER;
struct decoder_st
{
  int d;
};
struct encoder_st
{
  int e;
};

int decoder_run(void (*fn)(DECODER *, void *), DECODER *d);
int encoder_run(void (*fn)(ENCODER *, void *), ENCODER *e);

#endif
