/* For interop/c_member_aligned_by_alignof.kpp: members whose aligned attribute takes the alignment of a type, as clang's
   stddef.h writes max_align_t's, in GCC's spelling and C11's. */
struct SpecCounter { char kind; int count __attribute__((__aligned__(__alignof__(long long)))); };
struct SpecPair { char kind; char name __attribute__((aligned(2 * _Alignof(double)))); };
int spec_layout(int which);
