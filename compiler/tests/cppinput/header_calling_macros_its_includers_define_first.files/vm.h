/* The virtual machine (sqvm.h), with a macro reading its shared state. */
#pragma once

#define SHARED_OF(vm) (vm)->shared

struct VM
{
  int shared = 0;
};
