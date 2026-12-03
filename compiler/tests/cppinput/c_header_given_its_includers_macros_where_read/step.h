#ifndef STEP_H
#define STEP_H

/* Uses STEP, which main.c defines as 1 before its first #include of this file and as 2 before its second, which C
   skips (the guard): stepped adds 1. The converter gave it main.c's last #define of STEP, 2. */
static int stepped(int x)
{
  return x + STEP;
}

#endif
