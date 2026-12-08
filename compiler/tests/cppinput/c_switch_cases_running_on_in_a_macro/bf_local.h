#ifndef BF_LOCAL_H
#define BF_LOCAL_H

/* (the block cipher's header of macros, as OpenSSL's crypto/bf/bf_local.h) */
#define n2ln(c, l1, l2, n)                          \
  {                                                 \
    c += n;                                         \
    l1 = l2 = 0;                                    \
    switch (n)                                      \
    {                                               \
      case 8: l2 = ((unsigned long)(*(--(c))));     \
      /* fall through */                            \
      case 7: l2 |= ((unsigned long)(*(--(c)))) << 8;  \
      case 6: l2 |= ((unsigned long)(*(--(c)))) << 16; \
      case 5: l2 |= ((unsigned long)(*(--(c)))) << 24; \
      case 4: l1 = ((unsigned long)(*(--(c))));     \
      case 3: l1 |= ((unsigned long)(*(--(c)))) << 8;  \
      case 2: l1 |= ((unsigned long)(*(--(c)))) << 16; \
      case 1: l1 |= ((unsigned long)(*(--(c)))) << 24; \
    }                                               \
  }

/* (cases that end: a break, a block's break, a return; one that runs on into a case with a break, and one that says it
   does with GCC's attribute, which kpp reads as an empty statement) */
#define CLASSIFY(x, out)                             \
  switch (x)                                         \
  {                                                  \
    case 0: out = 10; break;                         \
    case 1: { out = 11; break; }                     \
    case 2: out = 12;                                \
    case 3: out += 1; break;                         \
    case 4: return 40;                               \
    case 5: out = 50; __attribute__((fallthrough));  \
    case 6: out += 6; break;                         \
    default: out = -1;                               \
  }

#endif
