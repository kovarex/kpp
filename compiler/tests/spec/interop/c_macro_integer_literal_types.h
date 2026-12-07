/* Object-like macros of integer literals as glibc's linux/audit.h writes AUDIT_ARCH_X86_64 (EM_X86_64 |
 * __AUDIT_ARCH_64BIT | __AUDIT_ARCH_LE, the 64-bit flag 0x80000000), with literals past int's range of each base. */
#define KPP_SPEC_SIGN_BIT 0x80000000
#define KPP_SPEC_LITTLE 0x40000000
#define KPP_SPEC_MACHINE 62
#define KPP_SPEC_ARCH (KPP_SPEC_MACHINE | KPP_SPEC_SIGN_BIT | KPP_SPEC_LITTLE)
#define KPP_SPEC_BIG_DECIMAL 3000000000
#define KPP_SPEC_OCTAL 020000000000
#define KPP_SPEC_SMALL 7
#define KPP_SPEC_UNSIGNED_BIG 5000000000u
#define KPP_SPEC_LONG_SIGN_BIT 0x80000000L
