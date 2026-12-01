/* Another source file including closure.h after vm.h, and defining a macro after helper.h. */
#include "pch.h"
#include "vm.h"
#include "closure.h"
#include "helper.h"

#define twice(value) ((value) + (value) + 100)

int sharedCount(VM* vm)
{
  Closure closure(vm);
  return closure.shared + 1;
}

int otherTwice(int value) { return twice(value); }
