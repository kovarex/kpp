/* For interop/c_internal_macro_naming_another_is_a_constant.kpp: glibc's bits/endian.h and endian.h, the byte order as
   macros of reserved names that name one another, `#define __LITTLE_ENDIAN 1234`, `#define __BYTE_ORDER
   __LITTLE_ENDIAN`, `#define __FLOAT_WORD_ORDER __BYTE_ORDER` and `#define BYTE_ORDER __BYTE_ORDER`. */
#define __KPP_LITTLE_ENDIAN 1234
#define __KPP_BIG_ENDIAN 4321
#define __KPP_BYTE_ORDER __KPP_LITTLE_ENDIAN
#define __KPP_FLOAT_WORD_ORDER __KPP_BYTE_ORDER
#define KPP_BYTE_ORDER __KPP_BYTE_ORDER
