#ifndef DSA_LOCAL_H
#define DSA_LOCAL_H

/* (as ml_dsa_local.h's `static inline uint32_t reduce_once(uint32_t x)`) */
static inline unsigned int reduce_once(unsigned int x)
{
  return x >= 7 ? x - 7 : x;
}

#endif
