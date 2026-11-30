/* Macros its includer chooses (FAST): the converter preprocesses the header once, without FAST, and converts its
   STEP and STEP_NAME as 1 and "slow", where main.c, which defines FAST first, has 2 and "fast". */
#ifndef STEP_H
#define STEP_H
#ifdef FAST
#define STEP 2
#define STEP_NAME "fast"
#else
#define STEP 1
#define STEP_NAME "slow"
#endif
#endif
