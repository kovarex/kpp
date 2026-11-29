/* For interop/c_macro_of_a_parenthesised_constant.kpp: object-like macros adding a number to another macro's constant in
   parentheses, which look like a cast (winbase.h's `#define WAIT_OBJECT_0 ((STATUS_WAIT_0 ) + 0 )`). */
typedef unsigned int my_dword;
#define ZZ_STATUS_WAIT_0 ((my_dword )0x00000000L)
#define ZZ_STATUS_ABANDONED_WAIT_0 ((my_dword )0x00000080L)
#define ZZ_WAIT_OBJECT_0 ((ZZ_STATUS_WAIT_0 ) + 0 )
#define ZZ_WAIT_ABANDONED_0 ((ZZ_STATUS_ABANDONED_WAIT_0 ) + 2 )
