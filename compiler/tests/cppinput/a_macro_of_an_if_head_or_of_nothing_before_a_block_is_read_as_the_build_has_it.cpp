// cppinput: macros of an `if`'s head that the build defines as nothing, used before a block (in an #ifdef group the
// build keeps, too), and one of an `if constexpr`'s head with its argument pasted into a name, are written out where C++
// reads them as a statement's head, as the build has them there (Cycles' bvh.h: `#define IF_USING_EMBREE` and `#define
// IF_NOT_USING_EMBREE` without Embree on the GPU, used as `IF_NOT_USING_EMBREE { ... }`; its features.h, `#define
// IF_KERNEL_NODES_FEATURE(feature) if constexpr ((node_feature_mask & (KERNEL_FEATURE_NODE_##feature)) != 0U)`, used as
// `IF_KERNEL_NODES_FEATURE (BSDF) { }` and `else IF_KERNEL_NODES_FEATURE (EMISSION) { ... } else { ... }`; toml11's
// `#define TOML11_CONSTEXPR_IF if constexpr`): the parse read the name and its block as a braced initializer, or a call
// and a block that no `else` follows, and lost the function's statements (closure.h's switch kept its `break;`s, an
// error in kpp). The macros its text names stay (KERNEL_FEATURE_NODE_BSDF a constant).
#define WITH_EMBREE

#if defined(WITH_EMBREE) && defined(WITH_EMBREE_GPU)
#  define IF_USING_EMBREE if (use_embree)
#  define IF_NOT_USING_EMBREE if (!use_embree)
#else
#  define IF_USING_EMBREE
#  define IF_NOT_USING_EMBREE
#endif

#define KERNEL_FEATURE_NODE_BSDF (1U << 0U)
#define KERNEL_FEATURE_NODE_EMISSION (1U << 1U)
#define IF_KERNEL_NODES_FEATURE(feature) \
  if constexpr ((node_feature_mask & (KERNEL_FEATURE_NODE_##feature)) != 0U)

#define CONSTEXPR_IF if constexpr

namespace cycles {

static int intersect(int x)
{
#ifdef WITH_EMBREE
  IF_USING_EMBREE
  {
    if (x > 5) {
      return 7;
    }
  }
#endif
  IF_NOT_USING_EMBREE
  {
    return x + 1;
  }
}

template<unsigned node_feature_mask> int closure(int type)
{
  IF_KERNEL_NODES_FEATURE (BSDF) {
  }
  else IF_KERNEL_NODES_FEATURE (EMISSION) {
    if (type != 1) {
      return 4;
    }
    switch (type) {
      case 1:
        type = 2;
        break;
      default:
        break;
    }
    return type;
  }
  else {
    return 3;
  }
  return 0;
}

template<typename T> int width()
{
  CONSTEXPR_IF (sizeof(T) == 8)
  {
    return 64;
  }
  else
  {
    return 32;
  }
}

static int after() { return 5; }

}  // namespace cycles

int main()
{
  return cycles::intersect(1) == 2 && cycles::intersect(6) == 7 && cycles::closure<2>(1) == 2 && cycles::closure<0>(1) == 3 &&
                 cycles::closure<1>(1) == 0 && cycles::width<long long>() == 64 && cycles::after() == 5 ?
             0 :
             1;
}
