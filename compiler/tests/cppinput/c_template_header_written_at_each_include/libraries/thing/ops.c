/* A template's header, which its includer includes again with other macros each time (SDL3's yuv_rgb_std.c, which
   includes yuv_rgb_std_func.h 19 times, each time with its RGB_FORMAT and STD_FUNCTION_NAME), and X macros, a list
   that each includer reads with its own macro (SDL_x11sym.h, which SDL_x11dyn.h includes to declare a pointer for
   each X11 function it lists, and SDL_x11dyn.c to define, load and clear them): written in place at each include
   (in-place-includes.txt), as C reads them there. Converted once, each was one text, which no include of it reads. */
#include "ops.h"

#define OP_NAME add
#define OP_KIND 1
#include "op_func.h"

#define OP_NAME sub
#define OP_KIND 2
#include "op_func.h"

/* An include in a comment is none, as C does not read it (yuv_rgb_sse.c's functions that SDL does not build):
#define OP_NAME mul
#define OP_KIND 3
#include "op_func.h"
*/

#define SYM(name, body) int name(int x) { return body; }
#include "syms.h"
#undef SYM

int main(void)
{
  return add(2, 3) == 5 && sub(2, 3) == 1 && twice(4) == 8 && thrice(2) == 6 ? 0 : 1;
}
