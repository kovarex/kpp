// The global Thing, which other.cpp sees without main.cpp's using-declaration.
#pragma once

struct Thing {
  int v = 9;
};

int read_other();
