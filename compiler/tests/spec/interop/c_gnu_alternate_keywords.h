/* For interop/c_gnu_alternate_keywords.kpp: GCC's other spellings of C's keywords signed, volatile and const, which
   Linux's headers use: asm-generic/int-ll64.h's `typedef __signed__ int __s32;` (the type of input_event's value and
   of v4l2_buffer's request_fd) and drm.h's `__volatile__ unsigned int lock;`, and `__signed`, `__volatile` and
   `__const`. */
typedef __signed__ char ga_s8;
typedef __signed__ short ga_s16;
typedef __signed__ int ga_s32;
__extension__ typedef __signed__ long long ga_s64;
typedef __signed short ga_short;
struct ga_event
{
  ga_s32 value;
  unsigned short code;
};
struct ga_lock
{
  __volatile__ unsigned int lock;
  __volatile int context;
  __const char *name;
};
static inline ga_s8 ga_low_byte(__const__ ga_s32 value) { return (ga_s8)value; }
