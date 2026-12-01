/* The source file's own header (sqobject.h), which pch.h includes after api.h: it calls IS_COUNTED and RAW_INIT. */
#pragma once

#define TYPE_OF(object) ((object).type)
#define COUNTED(object) IS_COUNTED(TYPE_OF(object))

struct Obj
{
  Obj(int type) : type(type)
  {
    RAW_INIT()
  }

  void addRef()
  {
    if (IS_COUNTED(type))
      ++refs;
  }

  int type = 0;
  int refs = 0;
  int raw = 1;
};
