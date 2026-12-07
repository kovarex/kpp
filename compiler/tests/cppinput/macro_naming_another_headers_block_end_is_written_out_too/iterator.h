// An iteration whose blocks one macro opens and another closes (Blender's BLI_iterator.hh).
#pragma once

struct Iterator
{
  int current;
  int end;
  bool valid;
};

#define ITER_BEGIN(callback_begin, callback_next, _end, _instance) \
  { \
    Iterator iter_macro; \
    for (callback_begin(&iter_macro, _end); iter_macro.valid; callback_next(&iter_macro)) { \
      int _instance = iter_macro.current;

#define ITER_END \
  } \
  iter_macro.valid = false; \
  } \
  ((void)0)
