/* A header guarded as opus's entcode.h is: `#if !defined(_entcode_H)` `# define _entcode_H (1)`, which
   is `#ifndef X` `#define X` written otherwise. */
#if !defined(_counting_H)
# define _counting_H (1)

typedef struct
{
  int value;
} counter;

int counter_next(counter *c);

#endif
