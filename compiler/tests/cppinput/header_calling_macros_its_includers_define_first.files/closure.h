/* A header two source files include, each after pch.h and vm.h (sqclosure.h): it calls SHARED_OF, and COUNTED, whose
   text calls IS_COUNTED and TYPE_OF. */
#pragma once

struct Closure
{
  Closure(VM* vm) : shared(SHARED_OF(vm)) {}

  bool counted(const Obj& object) const { return COUNTED(object); }

  int shared = 0;
};
