/* A default its includer gives first, which its own code uses: converted once, scaled multiplies by 1, where
   main.c's C build has it multiply by 3. */
#ifndef SCALE
#define SCALE 1
#endif

static int scaled(int x)
{
  return x * SCALE;
}
