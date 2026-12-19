// gflags' DEFINE_string (gflags.h, glog's GLOG_DEFINE_string through it), as Blender's extern/gflags has it but its last
// `using fLS::FLAGS_##name`: the expansion opens namespace fLS and constructs a StringFlagDestructor by parentheses from
// members of array elements, the class named as the namespace finds it.
#pragma once
#include <string>
#include <new>

namespace fLS
{
typedef std::string clstring;

class StringFlagDestructor
{
  void *current_storage_;
  void *defvalue_storage_;

public:
  StringFlagDestructor(void *current, void *defvalue) : current_storage_(current), defvalue_storage_(defvalue) {}
  ~StringFlagDestructor()
  {
    reinterpret_cast<clstring *>(current_storage_)->~clstring();
    reinterpret_cast<clstring *>(defvalue_storage_)->~clstring();
  }
};

inline clstring *dont_pass0toDEFINE_string(char *stringspot, const char *value)
{
  return new (stringspot) clstring(value);
}
}

#define DEFINE_string(name, val, txt) \
  namespace fLS { \
    using ::fLS::clstring; \
    using ::fLS::StringFlagDestructor; \
    static union { void* align; char s[sizeof(clstring)]; } s_##name[2]; \
    clstring* const FLAGS_no##name = ::fLS::dont_pass0toDEFINE_string(s_##name[0].s, val); \
    static StringFlagDestructor d_##name(s_##name[0].s, s_##name[1].s); \
    extern clstring& FLAGS_##name; \
    using fLS::FLAGS_##name; \
    clstring& FLAGS_##name = *FLAGS_no##name; \
  }
