#ifndef WORDS_H
#define WORDS_H

/* a C library's header, which knows nothing of C++ */

typedef unsigned int uint;

enum { WORD_SHORT = 1, WORD_LONG = 2 };

struct Word {
  int length;
  float weight;
};

int word_order(const char *left, const char *right);
int word_measure(int length, float *r_measured);
static inline int word_weight(struct Word word, uint times) { return (int)(word.weight * times) + word.length; }

#endif
