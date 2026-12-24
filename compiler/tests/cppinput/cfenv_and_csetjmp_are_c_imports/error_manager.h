#pragma once
#include <csetjmp>

struct ErrorManager {
  jmp_buf returnPoint;
  int errors = 0;
};

inline void fail(ErrorManager& manager)
{
  ++manager.errors;
  longjmp(manager.returnPoint, 1);
}
