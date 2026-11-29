#ifndef LIMITING_H
#define LIMITING_H

/* As opus's SigProc_FIX.h names silk_LIMIT: `#define silk_LIMIT_32 silk_LIMIT`, called with arguments, which
   the preprocessor rescans as silk_LIMIT's. The converter wrote the name out alone, a call of LIMIT, which no
   kpp function is. */
#define LIMIT(a, lo, hi) ((a) < (lo) ? (lo) : (a) > (hi) ? (hi) : (a))
#define LIMIT_32 LIMIT
#define LIMIT_INT LIMIT_32

#endif
