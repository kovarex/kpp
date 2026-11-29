/* A header of the library's own, not its interface: no C code outside the library includes it. */
#ifndef TOTALS_H
#define TOTALS_H

typedef struct
{
  int count;
  int total;
} stream_sum;

/* No interface header declares it: the converted files are its only callers, as zstd's cover.c's
   COVER_computeEpochs (cover.h). */
stream_sum stream_add(stream_sum sum, int value);

#endif
