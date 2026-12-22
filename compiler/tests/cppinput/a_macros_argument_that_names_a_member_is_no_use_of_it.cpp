// An argument that a macro puts where C++ takes a member's name and no expression gets no `this.`: the member that an
// expansion among a constructor's initializers initializes, and offsetof's member, also through a second macro
// (Cycles' CPUKernels, and its CUDA and HIP devices' KERNEL_DATA_ARRAY; until 2026-12-22 `this.first(...)` and
// `offsetof(KernelParams, this.image_info)`, neither of which kpp reads).
#include <cstddef>

typedef int (*Fn)(int);

static bool same(const char *a, const char *b)
{
  while (*a && *a == *b) {
    a++;
    b++;
  }
  return *a == *b;
}

struct KernelParams
{
  int data;
  int image_info;
  int tail[3];
};

static int kernel_first(int a) { return a + 1; }
static int kernel_avx2_first(int a) { return a + 10; }
static int kernel_second(int a) { return a + 2; }
static int kernel_avx2_second(int a) { return a + 20; }

template <typename F> struct Function
{
  Function(F plain, F avx2) : plain(plain), avx2(avx2) {}
  F plain, avx2;
};

struct Kernels
{
  Function<Fn> first;
  Function<Fn> second;
  int a, b, c;
  int twice(int value) const { return value * 2; }
  Kernels();
};

#define KERNEL_FUNCTIONS(name) kernel_##name, kernel_avx2_##name
#define REGISTER_KERNEL(name) name(KERNEL_FUNCTIONS(name))
#define TWO_OF(x, y, value) x(value), y{value + 1}
#define CALLED(f) f(4)
Kernels::Kernels()
    : /* Integrator. */
      REGISTER_KERNEL(first),
      REGISTER_KERNEL(second),
      TWO_OF(a, b, 7),
      c(CALLED(twice))
{
}

class Device
{
public:
  int image_info = 100;
  int tail = 1;

  int offset(const char *name) const
  {
#define OFFSET_OF(type, member) int(offsetof(type, member))
#define KERNEL_DATA_ARRAY(data_type, data_name) \
  if (same(name, #data_name)) { \
    return int(offsetof(KernelParams, data_name)) + OFFSET_OF(KernelParams, data_name); \
  }
#define ITEM_OFFSET(index) int(offsetof(KernelParams, tail[index]))
    KERNEL_DATA_ARRAY(int, data)
    KERNEL_DATA_ARRAY(int, image_info)
#undef KERNEL_DATA_ARRAY
    return image_info + ITEM_OFFSET(1);
  }
};

int main()
{
  const Kernels k;
  const Device d;
  if (k.first.plain(1) != 2 || k.second.avx2(1) != 21 || k.a != 7 || k.b != 8 || k.c != 8)
    return 1;
  return d.offset("data") == 0 && d.offset("image_info") == 8 && d.offset("x") == 112 ? 0 : 2;
}
