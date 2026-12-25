// What clang makes of a C++ library's `thread_local Local local;` whose class has a destructor.
#ifdef _MSC_VER
int __tlregdtor(void (*destroy)(void));
#else
int __cxa_thread_atexit(void (*destroy)(void*), void* object, void* module);
#endif
__declspec(dllimport) void AcquireSRWLockExclusive(void** lock);
__declspec(dllimport) void ReleaseSRWLockExclusive(void** lock);
void free(void* block);
void* malloc(unsigned long long size);
int puts(const char* text);

static void* lock;
static int destroyed;
static void* mainsBlock;
static _Thread_local void* block;

static void destroyLocal(void)
{
  AcquireSRWLockExclusive(&lock);
  ++destroyed;
  ReleaseSRWLockExclusive(&lock);
  if (block == mainsBlock)
    puts("the main thread's");
  free(block);
}

#ifndef _MSC_VER
static void destroyObject(void* object)
{
  (void)object;
  destroyLocal();
}
#endif

// (the main thread's first)
void useLocal(void)
{
  if (block)
    return;
  block = malloc(100);
  if (!mainsBlock)
    mainsBlock = block;
#ifdef _MSC_VER
  __tlregdtor(destroyLocal);
#else
  __cxa_thread_atexit(destroyObject, &block, 0);
#endif
}

int destroyedLocals(void) { return destroyed; }

// Visual C++ builds a library's thread_local variables here, before the thread's own function: in a TLS callback, which holds
// the loader's lock.
static void __stdcall buildLocals(void* module, unsigned long reason, void* reserved)
{
  (void)module;
  (void)reserved;
  if (reason != 2) // DLL_THREAD_ATTACH
    return;
  AcquireSRWLockExclusive(&lock);
  ReleaseSRWLockExclusive(&lock);
  free(malloc(10));
}
__attribute__((section(".CRT$XLC"), used)) static void (__stdcall* const buildLocalsEntry)(void*, unsigned long, void*) = buildLocals;
