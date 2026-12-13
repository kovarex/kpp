// cppinput: object-like macros that open and close a namespace (audaspace's `#define AUD_NAMESPACE_BEGIN namespace aud
// {` and `#define AUD_NAMESPACE_END }`; Cycles' CCL_NAMESPACE_BEGIN and CCL_NAMESPACE_END, -D flags of its build, which
// reach the converter in --convert-predefines' file: namespace_macros_read_as_namespaces.predefines here) are written
// out before the conversion reads the file, so that it reads their namespaces as C++ does: a `static` in one is the
// file's private name in that namespace (design.md 15; a global one until 2026-12-13, when kpp had private at a file's
// top level only), and so is one that a macro writes (Cycles' ccl_device, `static inline`). A `}` that closes a block
// that a function-like macro opened (Blender's DRIVER_TARGETS_LOOPER_END) is written out where it is used. The other
// -D flags of the file: an empty one is written out at its uses, as is a name (Blender's
// `-DLIBMV_GFLAGS_NAMESPACE=gflags`).
#define AUD_NAMESPACE_BEGIN namespace aud {
#define AUD_NAMESPACE_END }
#define DEVICE_INLINE static inline
#define LOOP_BEGIN(n) \
  { \
    int i = 0; \
    for (; i < (n); i++)
#define LOOP_END \
  } \
  ((void)0)

namespace flags
{
int verbosity = 2;
}

AUD_NAMESPACE_BEGIN
static const int KEEP = 10;
static int twice(int x)
{
  return 2 * x;
}
AUD_NAMESPACE_END

CCL_NAMESPACE_BEGIN
DEVICE_INLINE int thrice(int x)
{
  return 3 * x;
}
DLL_DECLARE int counted = 0;
CCL_NAMESPACE_END

static int sum(int n)
{
  int total = 0;
  LOOP_BEGIN(n) {
    total += i;
  }
  LOOP_END;
  return total;
}

int main()
{
  return aud::twice(aud::KEEP) + ccl::thrice(1) + ccl::counted + sum(4) + FLAGS_NAMESPACE::verbosity == 31 ? 0 : 1;
}
