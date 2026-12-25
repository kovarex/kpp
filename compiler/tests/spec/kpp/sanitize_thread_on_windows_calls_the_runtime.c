// A stand-in for ThreadSanitizer's runtime: it does what each call asks for and counts the calls by kind.
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;
typedef unsigned __int128 u128;

int reads, writes, entries, vptrReads, vptrUpdates, atomics, wrappedCalls, wrappedAllocations, wrappedRaises;

#define ACCESS(NAME) \
  void __tsan_read##NAME(void* p) { (void)p; ++reads; } \
  void __tsan_write##NAME(void* p) { (void)p; ++writes; } \
  void __tsan_read_write##NAME(void* p) { (void)p; ++reads; ++writes; } \
  void __tsan_volatile_read##NAME(void* p) { (void)p; ++reads; } \
  void __tsan_volatile_write##NAME(void* p) { (void)p; ++writes; } \
  void __tsan_unaligned_volatile_read##NAME(void* p) { (void)p; ++reads; } \
  void __tsan_unaligned_volatile_write##NAME(void* p) { (void)p; ++writes; } \
  void __tsan_unaligned_read##NAME(void* p) { (void)p; ++reads; } \
  void __tsan_unaligned_write##NAME(void* p) { (void)p; ++writes; } \
  void __tsan_unaligned_read_write##NAME(void* p) { (void)p; ++reads; ++writes; }
ACCESS(1)
ACCESS(2)
ACCESS(4)
ACCESS(8)
ACCESS(16)

void __tsan_init(void) {}
void __tsan_mutex_destroy(void* lock, unsigned flags) { (void)lock; (void)flags; }
void __tsan_acquire(void* address) { (void)address; }
void __tsan_release(void* address) { (void)address; }
void __tsan_ignore_thread_begin(void) {}
void __tsan_ignore_thread_end(void) {}
void __tsan_func_entry(void* p) { (void)p; ++entries; }
void __tsan_func_exit(void) {}
u64 __kpp_tsan_depth(void) { return 0; }
void __kpp_tsan_unwind_to(u64 depth) { (void)depth; }
void __tsan_vptr_read(void** p) { (void)p; ++vptrReads; }
void __tsan_vptr_update(void** p, void* value) { (void)p; (void)value; ++vptrUpdates; }

void* __tsan_memcpy(void* to, const void* from, u64 size) { return __builtin_memcpy(to, from, size); }
void* __tsan_memmove(void* to, const void* from, u64 size) { return __builtin_memmove(to, from, size); }
void* __tsan_memset(void* to, int value, u64 size) { return __builtin_memset(to, value, size); }

#define FETCH(BITS, OPERATION) \
  u##BITS __tsan_atomic##BITS##_fetch_##OPERATION(volatile u##BITS* p, u##BITS v, int order) \
  { (void)order; ++atomics; return __atomic_fetch_##OPERATION(p, v, __ATOMIC_SEQ_CST); }
#define ATOMIC(BITS) \
  u##BITS __tsan_atomic##BITS##_load(const volatile u##BITS* p, int order) { (void)order; ++atomics; return __atomic_load_n(p, __ATOMIC_SEQ_CST); } \
  void __tsan_atomic##BITS##_store(volatile u##BITS* p, u##BITS v, int order) { (void)order; ++atomics; __atomic_store_n(p, v, __ATOMIC_SEQ_CST); } \
  u##BITS __tsan_atomic##BITS##_exchange(volatile u##BITS* p, u##BITS v, int order) { (void)order; ++atomics; return __atomic_exchange_n(p, v, __ATOMIC_SEQ_CST); } \
  u##BITS __tsan_atomic##BITS##_compare_exchange_val(volatile u##BITS* p, u##BITS expected, u##BITS v, int order, int failOrder) \
  { (void)order; (void)failOrder; ++atomics; __atomic_compare_exchange_n(p, &expected, v, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST); return expected; } \
  FETCH(BITS, add) FETCH(BITS, sub) FETCH(BITS, and) FETCH(BITS, or) FETCH(BITS, xor) FETCH(BITS, nand)
ATOMIC(8)
ATOMIC(16)
ATOMIC(32)
ATOMIC(64)

// (not atomic: x86-64's 16-byte operations are a library's, and no program here has one)
#define FETCH_128(OPERATION, RESULT) \
  u128 __tsan_atomic128_fetch_##OPERATION(volatile u128* p, u128 v, int order) { (void)order; u128 old = *p; *p = RESULT; return old; }
FETCH_128(add, old + v)
FETCH_128(sub, old - v)
FETCH_128(and, old & v)
FETCH_128(or, old | v)
FETCH_128(xor, old ^ v)
FETCH_128(nand, ~(old & v))
u128 __tsan_atomic128_load(const volatile u128* p, int order) { (void)order; return *p; }
void __tsan_atomic128_store(volatile u128* p, u128 v, int order) { (void)order; *p = v; }
u128 __tsan_atomic128_exchange(volatile u128* p, u128 v, int order) { (void)order; u128 old = *p; *p = v; return old; }
u128 __tsan_atomic128_compare_exchange_val(volatile u128* p, u128 expected, u128 v, int order, int failOrder)
{
  (void)order;
  (void)failOrder;
  u128 old = *p;
  if (old == expected)
    *p = v;
  return old;
}
void __tsan_atomic_thread_fence(int order) { (void)order; __atomic_thread_fence(__ATOMIC_SEQ_CST); }
void __tsan_atomic_signal_fence(int order) { (void)order; }

int twice(int value) { return 2 * value; }
int kpp_tsan_twice(int value) { ++wrappedCalls; return twice(value); }

__declspec(dllimport) void RaiseException(unsigned long code, unsigned long flags, unsigned long count, const u64* arguments);
void kpp_tsan_RaiseException(unsigned long code, unsigned long flags, unsigned long count, const u64* arguments)
{
  ++wrappedRaises;
  RaiseException(code, flags, count, arguments);
}

// The functions kpp wraps for every program (Driver/ThreadSanitizer.cpp's table), as they are.
#define LOCK(RESULT, NAME) \
  __declspec(dllimport) RESULT NAME(void* lock); \
  RESULT kpp_tsan_##NAME(void* lock) { return NAME(lock); }
LOCK(void, AcquireSRWLockExclusive)
LOCK(void, AcquireSRWLockShared)
LOCK(void, ReleaseSRWLockExclusive)
LOCK(void, ReleaseSRWLockShared)
LOCK(u8, TryAcquireSRWLockExclusive)
LOCK(u8, TryAcquireSRWLockShared)
__declspec(dllimport) int SleepConditionVariableSRW(void* condition, void* lock, u32 milliseconds, u32 flags);
int kpp_tsan_SleepConditionVariableSRW(void* condition, void* lock, u32 milliseconds, u32 flags)
{
  return SleepConditionVariableSRW(condition, lock, milliseconds, flags);
}
__declspec(dllimport) void* CreateThread(void* attributes, u64 stackSize, void* start, void* parameter, u32 flags, u32* id);
void* kpp_tsan_CreateThread(void* attributes, u64 stackSize, void* start, void* parameter, u32 flags, u32* id)
{
  return CreateThread(attributes, stackSize, start, parameter, flags, id);
}
__declspec(dllimport) u32 WaitForSingleObject(void* handle, u32 milliseconds);
u32 kpp_tsan_WaitForSingleObject(void* handle, u32 milliseconds) { return WaitForSingleObject(handle, milliseconds); }
__declspec(dllimport) void* GetProcAddress(void* module, const char* name);
void* kpp_tsan_GetProcAddress(void* module, const char* name) { return GetProcAddress(module, name); }
#ifdef _MSC_VER
int __tlregdtor(void (*function)(void));
int kpp_tsan___tlregdtor(void (*function)(void)) { return __tlregdtor(function); }
#endif

void* malloc(u64 size);
void* kpp_tsan_malloc(u64 size) { ++wrappedAllocations; return malloc(size); }
void* calloc(u64 count, u64 size);
void* kpp_tsan_calloc(u64 count, u64 size) { return calloc(count, size); }
void* realloc(void* block, u64 size);
void* kpp_tsan_realloc(void* block, u64 size) { return realloc(block, size); }
void free(void* block);
void kpp_tsan_free(void* block) { free(block); }
void* _aligned_malloc(u64 size, u64 alignment);
void* kpp_tsan__aligned_malloc(u64 size, u64 alignment) { return _aligned_malloc(size, alignment); }
void* _aligned_realloc(void* block, u64 size, u64 alignment);
void* kpp_tsan__aligned_realloc(void* block, u64 size, u64 alignment) { return _aligned_realloc(block, size, alignment); }
void _aligned_free(void* block);
void kpp_tsan__aligned_free(void* block) { _aligned_free(block); }
char* _strdup(const char* text);
char* kpp_tsan__strdup(const char* text) { return _strdup(text); }
char* kpp_tsan_strdup(const char* text) { return _strdup(text); }
u16* _wcsdup(const u16* text);
u16* kpp_tsan__wcsdup(const u16* text) { return _wcsdup(text); }
