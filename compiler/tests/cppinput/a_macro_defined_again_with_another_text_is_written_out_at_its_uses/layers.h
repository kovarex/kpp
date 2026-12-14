// A header that defines LAYER_NAME and LAYER_COUNT twice, which leaves its includers the second texts, UNIT twice
// with SQUARE naming it, 4 in small_square() and 9 in its includers, and STEP in each of two methods' bodies, their
// constants.
#pragma once

#define LAYER_NAME layer_base
#define LAYER_COUNT 2
int LAYER_NAME();
#undef LAYER_NAME
#undef LAYER_COUNT

#define LAYER_NAME layer_top
#define LAYER_COUNT 3
int LAYER_NAME();

#define UNIT 2
#define SQUARE (UNIT * UNIT)
inline int small_square() { return SQUARE; }
#undef UNIT
#define UNIT 3

struct Layer
{
  int index;

  int scaled() const
  {
#define STEP 2
    return index * STEP;
#undef STEP
  }

  int shifted() const
  {
#define STEP 3
    return index + STEP;
#undef STEP
  }
};
