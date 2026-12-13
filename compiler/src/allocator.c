// kpp's allocator (docs/build.md, "The allocator"): rpmalloc 1.4.5 (third_party/rpmalloc), malloc,
// free and the rest for the whole process, operator new (which calls malloc) and the C runtime's own
// allocations included. Compiled into this one file so that kppAllocatorNextBlock, the self-check's
// half (allocator.cpp), can read the calling thread's heap.
// - Windows (the static C runtime, /MT, CMakeLists.txt): rpmalloc's own malloc.c defines malloc and
//   the C runtime's _malloc_base family, which the linker takes before libucrt's; a thread's heap is
//   made at its first allocation and released at its exit by a fiber-local storage callback. The
//   configuration LLVM's Windows release builds into LLVMSupport.lib, which before 2026-11-09 gave
//   kpp built with LLVM this allocator by accident (LLVMSupport.lib's copy is no longer linked: these
//   definitions come first).
// - POSIX (Linux, FreeBSD): malloc and the rest are defined below, in the executable, where they
//   interpose libc's for every library (glibc and FreeBSD's libc support it). Not rpmalloc's preload
//   mode: it replaces pthread_create through dlsym, and finalizes the allocator from a destructor at
//   exit while kpp's detached threads (the compile server's idle check) may still allocate. Here a
//   thread's heap is made at its first allocation, and released at its exit by a pthread key's
//   destructor.

// - macOS: not yet (2026-11-13). A definition of malloc in the executable is not taken by libSystem
//   or libc++ (two-level namespace), so a block from libc++'s operator new would reach rpmalloc's free;
//   rpmalloc there needs a malloc zone of its own. kpp uses macOS's malloc, and --version says so.

#if defined(__APPLE__)

#include <stddef.h>

const char* kppAllocatorName(void)
{
  return "macOS's malloc (rpmalloc is not used on macOS yet)";
}

void* kppAllocatorNextBlock(size_t size)
{
  (void)size;
  return 0;
}

size_t kppAllocatorTrim(size_t keepBytes)
{
  (void)keepBytes;
  return 0;
}

#else

#if defined(_WIN32)
#  define ENABLE_OVERRIDE 1
#  define ENABLE_PRELOAD 1
#else
#  define ENABLE_OVERRIDE 0
#  define ENABLE_PRELOAD 0
#endif
// 64 KB spans mapped 1 MB at a time, not 4 MB: an idle server keeps less of each mapping committed.
#define DEFAULT_SPAN_MAP_COUNT 16
#include "../third_party/rpmalloc/rpmalloc.c"

// ---------------- Giving memory back while the process waits ----------------
// rpmalloc keeps every span a thread freed: an ending thread's caches go to the global cache, whose limits a
// compiler never meets, and what is freed after its thread ended waits in that thread's heap for a later
// thread to take the heap over. kppAllocatorTrim unmaps those spans. A living thread's own caches stay: they
// have no lock.

// A master span unmapped before its subspans stays committed and is never used again.
static int kppTrimKeeps(span_t* span)
{
  return (span->flags & SPAN_FLAG_MASTER) && atomic_load32(&span->remaining_spans) > (int32_t)span->span_count;
}

static size_t kppTrimUnmap(span_t* span)
{
  size_t bytes = (size_t)span->span_count * _memory_span_size;
  _rpmalloc_span_unmap(span);
  return bytes;
}

// Unmaps the spans of a cache's array but the first `keep` and those that must stay; the new count.
static size_t kppTrimArray(span_t** spans, size_t count, size_t keep, size_t* bytes)
{
  size_t kept = 0;
  for (size_t i = 0; i < count; ++i)
    if (kept < keep || kppTrimKeeps(spans[i]))
      spans[kept++] = spans[i];
    else
      *bytes += kppTrimUnmap(spans[i]);
  return kept;
}

// A heap no thread owns, taken off the orphans' list: what was freed into it since its thread ended, and its
// caches. As its owner for the while, since a huge block is unmapped by its heap's owner alone.
static void kppTrimHeap(heap_t* heap, size_t* bytes)
{
  heap->owner_thread = get_thread_id();
  _rpmalloc_heap_cache_adopt_deferred(heap, 0);
  for (size_t iclass = 0; iclass < SIZE_CLASS_COUNT; ++iclass)
  {
    span_t* span = heap->size_class[iclass].cache;
    if (span && !kppTrimKeeps(span))
    {
      heap->size_class[iclass].cache = 0;
      *bytes += kppTrimUnmap(span);
    }
  }
#if ENABLE_THREAD_CACHE
  heap->span_cache.count = kppTrimArray(heap->span_cache.span, heap->span_cache.count, 0, bytes);
  for (size_t iclass = 0; iclass < LARGE_CLASS_COUNT - 1; ++iclass)
  {
    span_large_cache_t* cache = heap->span_large_cache + iclass;
    cache->count = kppTrimArray(cache->span, cache->count, 0, bytes);
  }
#endif
}

// The bytes given back. `keepBytes` of single spans stay in the global cache, for a small build to start from.
size_t kppAllocatorTrim(size_t keepBytes)
{
  size_t bytes = 0;
  if (!_rpmalloc_initialized)
    return 0;
  while (!atomic_cas32_acquire(&_memory_global_lock, 1, 0))
    _rpmalloc_spin();
  heap_t* orphans = _memory_orphan_heaps;
  _memory_orphan_heaps = 0;
  atomic_store32_release(&_memory_global_lock, 0);
  for (heap_t* heap = orphans; heap; heap = heap->next_orphan)
    kppTrimHeap(heap, &bytes);
  while (!atomic_cas32_acquire(&_memory_global_lock, 1, 0))
    _rpmalloc_spin();
  while (orphans)
  {
    heap_t* next = orphans->next_orphan;
    _rpmalloc_heap_orphan(orphans, 0);
    orphans = next;
  }
  atomic_store32_release(&_memory_global_lock, 0);
#if ENABLE_GLOBAL_CACHE
  for (size_t iclass = 0; iclass < LARGE_CLASS_COUNT; ++iclass)
  {
    global_cache_t* cache = &_memory_span_cache[iclass];
    // Taken out under the lock and unmapped after it: an allocating thread never waits for the unmaps.
    span_t* taken = 0;
    span_t* overflow = 0;
    size_t kept = 0;
    size_t keep = iclass ? 0 : keepBytes / _memory_span_size;
    while (!atomic_cas32_acquire(&cache->lock, 1, 0))
      _rpmalloc_spin();
    for (size_t i = 0; i < cache->count; ++i)
    {
      span_t* span = cache->span[i];
      if (kept < keep || kppTrimKeeps(span))
        cache->span[kept++] = span;
      else
      {
        span->next = taken;
        taken = span;
      }
    }
    cache->count = (uint32_t)kept;
    while (cache->overflow)
    {
      span_t* span = cache->overflow;
      cache->overflow = span->next;
      span_t** list = kppTrimKeeps(span) ? &overflow : &taken;
      span->next = *list;
      *list = span;
    }
    cache->overflow = overflow;
    atomic_store32_release(&cache->lock, 0);
    while (taken)
    {
      span_t* next = taken->next;
      bytes += kppTrimUnmap(taken);
      taken = next;
    }
  }
#endif
  return bytes;
}

#if !defined(_WIN32)

#include <pthread.h>

// Releases a thread's heap at its exit (after its C++ thread_local destructors, which glibc runs first).
static pthread_key_t kppThreadKey;

static void kppThreadExit(void* value)
{
  (void)value;
  rpmalloc_thread_finalize(1);
}

// The first allocation of a thread: its heap, and of the process (on the main thread, before any
// other thread exists): rpmalloc itself.
static void kppThreadStart(void)
{
  if (!_rpmalloc_initialized)
  {
    rpmalloc_set_main_thread();
    rpmalloc_initialize();
    pthread_key_create(&kppThreadKey, kppThreadExit);
  }
  else
    rpmalloc_thread_initialize();
  pthread_setspecific(kppThreadKey, (void*)1);
}

static inline void kppThreadHeap(void)
{
  if (UNEXPECTED(!get_thread_heap_raw()))
    kppThreadStart();
}

#define KPP_ALLOCATOR __attribute__((visibility("default")))

KPP_ALLOCATOR void* malloc(size_t size)
{
  kppThreadHeap();
  return rpmalloc(size);
}

KPP_ALLOCATOR void* calloc(size_t count, size_t size)
{
  kppThreadHeap();
  return rpcalloc(count, size);
}

KPP_ALLOCATOR void* realloc(void* block, size_t size)
{
  kppThreadHeap();
  return rprealloc(block, size);
}

KPP_ALLOCATOR void* reallocarray(void* block, size_t count, size_t size)
{
  size_t total;
  if (__builtin_mul_overflow(count, size, &total))
  {
    errno = ENOMEM;
    return 0;
  }
  kppThreadHeap();
  return rprealloc(block, total);
}

// (rpfree needs no heap of the calling thread: a block's span names its own)
KPP_ALLOCATOR void free(void* block)
{
  rpfree(block);
}

KPP_ALLOCATOR void* aligned_alloc(size_t alignment, size_t size)
{
  kppThreadHeap();
  return rpaligned_alloc(alignment, size);
}

KPP_ALLOCATOR void* memalign(size_t alignment, size_t size)
{
  kppThreadHeap();
  return rpmemalign(alignment, size);
}

KPP_ALLOCATOR int posix_memalign(void** block, size_t alignment, size_t size)
{
  kppThreadHeap();
  return rpposix_memalign(block, alignment, size);
}

KPP_ALLOCATOR void* valloc(size_t size)
{
  kppThreadHeap();
  return rpaligned_alloc(_memory_page_size, size);
}

KPP_ALLOCATOR void* pvalloc(size_t size)
{
  kppThreadHeap();
  size_t pages = (size + _memory_page_size - 1) / _memory_page_size;
  return rpaligned_alloc(_memory_page_size, (pages ? pages : 1) * _memory_page_size);
}

KPP_ALLOCATOR size_t malloc_usable_size(void* block)
{
  return block ? rpmalloc_usable_size(block) : 0;
}

#endif

const char* kppAllocatorName(void)
{
  return "rpmalloc 1.4.5";
}

// The block the next allocation of `size` bytes (a small one: at most SMALL_SIZE_LIMIT, 1024) on this
// thread takes from rpmalloc: the head of its size class's free list in this thread's heap, made
// non-empty first; 0 if it stays empty. allocator.cpp's check compares what malloc, operator new and
// the C runtime's strdup return with it: a block of another allocator is never this one.
void* kppAllocatorNextBlock(size_t size)
{
#if !defined(_WIN32)
  kppThreadHeap();
#endif
  void* first = rpmalloc(size == 0 ? 1 : size); // (this thread's heap made, the size class's span taken)
  heap_t* heap = get_thread_heap_raw();
  if (!heap || !first || size > SMALL_SIZE_LIMIT)
    return 0;
  heap_size_class_t* sizeClass = heap->size_class + ((size + (SMALL_GRANULARITY - 1)) >> SMALL_GRANULARITY_SHIFT);
  for (int i = 0; i < 4 && !sizeClass->free_list; ++i)
    rpfree(rpmalloc(size)); // (a freed block goes to its span's list, not the heap's)
  rpfree(first);
  return sizeClass->free_list;
}

#endif
