/* A macro whose body is statements that end in uses of function-like macros whose bodies are statements is used as
   a statement without a `;` after it too: yuv_rgb_sse_func.h's PACK_PIXEL, declarations and then two uses of
   PACK_RGB565_32, whose body is a block (its RGB24 variant ends in PACK_RGB24_32, uses of PACK_RGB24_32_STEP1 and
   _STEP2, whose bodies are assignments), before SAVE_LINE1. The parse read PACK_PIXEL and the name after it as a
   declaration ("expected ';' after declaration"). A function-like macro of the name, whose uses a `(` follows, may be
   beside it, as yuv_rgb_std_func.h's PACK_PIXEL(rgb_ptr) is. */
#define PACK(total) total = 10

static int packed(void)
{
  int total = 0;
  PACK(total);
  return total;
}

#undef PACK

#define ADD_TO(total, x) { total += x; }
#define TWICE(total, x) ADD_TO(total, x) ADD_TO(total, x)
#define STEP_TWICE(total, x) total += x; total += x;
#define FOUR_TIMES(total, x) STEP_TWICE(total, x) STEP_TWICE(total, x)
#define PACK int sum = 0; TWICE(sum, 3) FOUR_TIMES(sum, 1)
#define SAVE result = sum; saved = 1;

int main(void)
{
  int result = 0, saved = 0;
  for (int i = 0; i < 2; ++i)
  {
    PACK
    SAVE
    if (result != 10 || !saved)
      return 1;
  }
  return packed() == 10 ? 0 : 1;
}
