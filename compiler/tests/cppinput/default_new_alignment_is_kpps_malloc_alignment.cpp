// cppinput: __STDCPP_DEFAULT_NEW_ALIGNMENT__, the alignment C++'s operator new(size_t) gives ([cpp.predefined] 1), is
// kpp's: std::mallocAlignment, what a new-expression's block is aligned to on every target, also in a macro's expansion.
// Blender's MEM_CXX_CLASS_ALLOC_FUNCS gives it to its allocator in each class's operator new; until 2026-12-07 it stayed
// the C++ compiler's name, "not declared" (401 errors of kpp's check of Blender's conversion).
#include <cstddef>
#include <cstdlib>

static size_t requested = 0;

#define CLASS_ALLOC_FUNCS(_id) \
 public: \
  void *operator new(size_t bytes) \
  { \
    requested = __STDCPP_DEFAULT_NEW_ALIGNMENT__; \
    return std::malloc(bytes); \
  } \
  void operator delete(void *block) \
  { \
    std::free(block); \
  }

class Node
{
 public:
  int value = 0;

  CLASS_ALLOC_FUNCS("Node")
};

int main()
{
  static_assert(__STDCPP_DEFAULT_NEW_ALIGNMENT__ >= alignof(void *), "a pointer fits");
  Node *node = new Node;
  node->value = 5;
  bool aligned = reinterpret_cast<size_t>(node) % __STDCPP_DEFAULT_NEW_ALIGNMENT__ == 0;
  int value = node->value;
  delete node;
  return aligned && requested == 16 && value == 5 ? 0 : 1;
}
