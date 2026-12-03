/* A member its includer leaves out (NO_HEIGHT): one struct shape for every file, where C has one without h in
   main.c. */
struct shape
{
  int w;
#ifndef NO_HEIGHT
  int h;
#endif
};
