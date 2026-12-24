// The global Thing, which other.cpp sees without things.h.
#pragma once

struct Thing {
  int v = 9;
};

int read_other();
