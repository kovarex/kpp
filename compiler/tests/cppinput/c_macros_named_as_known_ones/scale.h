#ifndef SCALE_H
#define SCALE_H

/* As zconf.h has it: nothing, as Windows' own. */
#ifndef FAR
#define FAR
#endif

#define TEXT(x) ((x) * 2)
#define NEAR 3

int scaled(const int FAR *values, int count);

#endif
