/* For interop/c_macro_string_concatenation.kpp: object-like macros whose body is string literals beside each other, or
   beside the names of macros of one, which C reads as one literal: glibc's inttypes.h (`# define __PRI64_PREFIX "l"`,
   `# define PRId64 __PRI64_PREFIX "d"`), wincrypt.h's `#define CERT_EFSBLOB_REGPATH
   CERT_GROUP_POLICY_SYSTEM_STORE_REGPATH L"\\EFS"`. */
#define __CC_PRI64_PREFIX "l"
#define CC_PRId64 __CC_PRI64_PREFIX "d"
#define CC_PRIx64 __CC_PRI64_PREFIX "x"
#define CC_TWO "ab" "cd"
#define CC_NESTED CC_PRId64 "!"
#define CC_STORE_REGPATH L"Software\\Policies"
#define CC_EFSBLOB_REGPATH CC_STORE_REGPATH L"\\EFS"
