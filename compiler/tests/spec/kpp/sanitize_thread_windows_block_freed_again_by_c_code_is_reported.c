// A library that frees and moves what it is given.
#include <stdlib.h>

void dropBlock(void* block) { free(block); }
void* moveBlock(void* block) { return realloc(block, 200); }
void* makeBlock(void) { return malloc(100); }
