// A library with locks of its own, one of them found by its name while the program runs, as SDL finds its.
typedef void (*LockFunction)(void** lock);

__declspec(dllimport) void AcquireSRWLockExclusive(void** lock);
__declspec(dllimport) void ReleaseSRWLockExclusive(void** lock);
__declspec(dllimport) void* CreateThread(void* attributes, unsigned long long stackSize, unsigned long (*start)(void*), void* parameter,
                                         unsigned long flags, unsigned long* id);
__declspec(dllimport) unsigned long WaitForSingleObject(void* handle, unsigned long milliseconds);
__declspec(dllimport) void* GetModuleHandleA(const char* name);
__declspec(dllimport) LockFunction GetProcAddress(void* module, const char* name);
void free(void* block);
void* malloc(unsigned long long size);

static void* named;
static void* found;

void lockNamed(void) { AcquireSRWLockExclusive(&named); }
void unlockNamed(void) { ReleaseSRWLockExclusive(&named); }
void lockFound(void) { GetProcAddress(GetModuleHandleA("kernel32.dll"), "AcquireSRWLockExclusive")(&found); }
void unlockFound(void) { GetProcAddress(GetModuleHandleA("kernel32.dll"), "ReleaseSRWLockExclusive")(&found); }

int* makeBlock(void) { return malloc(40000); }
void dropBlock(int* block) { free(block); }

static unsigned long run(void* function)
{
  ((void (*)(void))function)();
  return 0;
}

void* startWork(void (*function)(void)) { return CreateThread(0, 0, run, (void*)function, 0, 0); }
void awaitWork(void* thread) { WaitForSingleObject(thread, 0xFFFFFFFF); }
