/* A typedef of a pointer to each function syms.h lists and a variable of it, declared by a macro's uses at file scope,
   as SDL_x11dyn.h declares its pointers to X11's functions with SDL_X11_SYM. The parse reads each use as a macro's, so
   the declarations are in none of the files the converter reads, but the code calls them, and C converts a string
   literal given to a char* parameter, where kpp asks for a cast (SDL3 gives X11_XrmGetResource's char* "Xft.dpi"). The
   converter reads the expansions at file scope as C and converts a call's arguments by their declarations. */
struct Buffer
{
  char text[16];
};

#define SYM(rc, fn, params) \
  typedef rc (*DYNFN_##fn) params; \
  extern DYNFN_##fn dyn_##fn;
#include "syms.h"
