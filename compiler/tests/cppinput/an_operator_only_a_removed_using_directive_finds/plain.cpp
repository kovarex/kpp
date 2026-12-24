#include "kinds.h"

using namespace lib;

int lib::plain()
{
  Out out;
  out << Line << 3;
  return out.written;
}

int main() { return drawn() == 81 && nearer() == 26 && hidden() == 29 && plain() == 23 ? 0 : 1; }
