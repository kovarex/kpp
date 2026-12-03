#ifndef INLINES_H
#define INLINES_H

/* Includes no header: sigproc.h, which includes it, defines RSHIFT and SMULBB first (opus's silk/Inlines.h and
   SigProc_FIX.h). The conversion of this file knew neither, and left calls of them, which no kpp function is:
   includer-headers.txt names sigproc.h its provider. */
static inline int scaled_square(int x)
{
  return RSHIFT(SMULBB(x, x), 2);
}

#endif
