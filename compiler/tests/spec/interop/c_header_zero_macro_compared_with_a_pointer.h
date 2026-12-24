/* For interop/c_header_zero_macro_compared_with_a_pointer.kpp: macros of a literal zero that C and C++ code compare
   pointers with, as X11's `#define None 0L` and OpenXR's XR_NULL_HANDLE (`0` outside C++). */
#define NO_WINDOW 0L
#define NO_HANDLE 0
typedef struct HandleRecord* Handle;
static inline Handle open_handle(int open)
{
  static int storage;
  return open ? (Handle)&storage : (Handle)0;
}
