/* The functions that dyn.h declares pointers to and dyn.c defines, as SDL's SDL_x11sym.h lists X11's: a use of SYM each,
   of the definition that the file including this one as its own code gives (in-place-includes.txt), or of none. */
#ifndef SYM
#define SYM(rc, fn, params)
#endif

SYM(int, count_name, (char *name, const char *suffix))
SYM(void, fill, (struct Buffer *buffer, char *text))

#undef SYM
