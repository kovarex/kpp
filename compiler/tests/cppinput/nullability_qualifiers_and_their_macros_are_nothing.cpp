/* Clang's nullability qualifiers say nothing of a pointer's type or of its code, only what clang's warnings and
   sanitizers check: they go, and a macro of one is a macro of nothing, which goes at its uses (Vulkan Memory
   Allocator's `#define VMA_NULLABLE _Nullable` under clang, `VmaAllocator VMA_NULLABLE allocator`), and so does a
   macro of such a macro (VMA_NOT_NULL_NON_DISPATCHABLE's `#define VMA_NOT_NULL_NON_DISPATCHABLE VMA_NOT_NULL`). The
   conversion's parse passes over such a macro where a qualifier stands: after a type (`AllocatorHandle NOT_NULL
   handle`, `void* NULLABLE user`) or its `*` (`Allocator* NULLABLE* NOT_NULL_HANDLE out`). A literal's text keeps
   the word, a raw string's too. */
#ifndef NULLABLE
#define NULLABLE _Nullable
#endif
#define NOT_NULL _Nonnull
#define NOT_NULL_HANDLE NOT_NULL

struct Allocator
{
  int size;
  void* NULLABLE user;
};

typedef Allocator* AllocatorHandle;

int allocate(const Allocator* NOT_NULL info, Allocator* NULLABLE* NOT_NULL_HANDLE out)
{
  *out = nullptr;
  return info->size;
}

int sizeOf(AllocatorHandle NOT_NULL handle) { return handle->size; }

int main()
{
  Allocator a{4, nullptr};
  Allocator* result = &a;
  int* _Null_unspecified p = nullptr;
  const char* raw = R"(a "_Nullable" b)";
  const char* plain = "_Nonnull";
  int thousand = 1'000; int* _Nonnull q = &thousand;
  int words = (raw[3] == '_' ? 0 : 1) + (plain[0] == '_' ? 0 : 1) + (*q == 1000 ? 0 : 1);
  return allocate(&a, &result) - sizeOf(&a) + (result == nullptr ? 0 : 1) + (p ? 1 : 0) + (a.user ? 1 : 0) + words;
}
