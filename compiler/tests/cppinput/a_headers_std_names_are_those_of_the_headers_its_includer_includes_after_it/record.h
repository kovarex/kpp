// A header that one source file reads after std_all.h's `using namespace std;` and the other without it: its names
// are its own, as the files that read it without the directive have them (Blender's mathutils.hh, whose
// BASE_MATH_MEMBERS declares a member `data`, read after a Freestyle header's `using namespace std;` in Freestyle's
// files only).
#pragma once

#define RECORD_MEMBERS(_data) \
  int size; \
  float *_data;

struct Record
{
  RECORD_MEMBERS(data)
};

inline float first(const Record &record) { return record.size > 0 ? record.data[0] : 0.0f; }
