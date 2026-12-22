#include "message.h"

static int count = 0;

void debug(const char *text) { count += text[0] == 'a'; }

int messages() { return count; }
