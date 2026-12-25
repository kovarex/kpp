// What the wrappers of the heap's functions tell the runtime, and what they give the program: blocks that move, blocks of
// one side freed by the other, last errors. With an argument: `free`, a block freed while another thread still writes it,
// `moved`, a write to a block realloc moved, `twice`, a block freed twice, `inside`, a race in the last block of many, or `times`, what calls take.
#include <windows.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

HANDLE kpp_tsan_CreateThread(SECURITY_ATTRIBUTES*, SIZE_T, LPTHREAD_START_ROUTINE, void*, DWORD, DWORD*);
DWORD kpp_tsan_WaitForSingleObject(HANDLE, DWORD);
void* kpp_tsan_malloc(size_t);
void* kpp_tsan_calloc(size_t, size_t);
void* kpp_tsan_realloc(void*, size_t);
void kpp_tsan_free(void*);
void* kpp_tsan__aligned_malloc(size_t, size_t);
void* kpp_tsan__aligned_realloc(void*, size_t, size_t);
void kpp_tsan__aligned_free(void*);
char* kpp_tsan__strdup(const char*);
wchar_t* kpp_tsan__wcsdup(const wchar_t*);

static HANDLE event;

static DWORD WINAPI write(void* block)
{
  *(int*)block = 1;
  SetEvent(event);
  return 0;
}

static DWORD WINAPI release(void* block)
{
  kpp_tsan_free(block);
  SetEvent(event);
  return 0;
}

static DWORD WINAPI grow(void* block)
{
  *(void**)block = kpp_tsan_realloc(*(void**)block, 200);
  SetEvent(event);
  return 0;
}

// The runtime does not see the event, so nothing orders the thread's part before what follows.
static void runUnordered(LPTHREAD_START_ROUTINE function, void* parameter)
{
  kpp_tsan_CreateThread(NULL, 0, function, parameter, 0, NULL);
  WaitForSingleObject(event, INFINITE);
}

static void runJoined(LPTHREAD_START_ROUTINE function, void* parameter)
{
  HANDLE thread = kpp_tsan_CreateThread(NULL, 0, function, parameter, 0, NULL);
  kpp_tsan_WaitForSingleObject(thread, INFINITE);
  CloseHandle(thread);
}

static double milliseconds(void)
{
  LARGE_INTEGER count, frequency;
  QueryPerformanceCounter(&count);
  QueryPerformanceFrequency(&frequency);
  return count.QuadPart * 1000.0 / frequency.QuadPart;
}

static void measure(void)
{
  void* blocks[1000];
  for (size_t size = 16; size <= 256 * 1024; size *= 16)
    for (int wrapped = 0; wrapped < 2; ++wrapped)
    {
      double start = milliseconds();
      for (int round = 0; round < 20; ++round)
      {
        for (int i = 0; i < 1000; ++i)
          blocks[i] = wrapped ? kpp_tsan_malloc(size) : malloc(size);
        for (int i = 0; i < 1000; ++i)
          wrapped ? kpp_tsan_free(blocks[i]) : free(blocks[i]);
      }
      printf("%s %zu bytes: %.0f ns\n", wrapped ? "wrapped" : "plain", size, (milliseconds() - start) * 1e6 / 20000);
    }
  for (int i = 0; i < 3; ++i)
  {
    double start = milliseconds();
    void* block = kpp_tsan_malloc((size_t)1 << 30);
    double allocated = milliseconds();
    kpp_tsan_free(block);
    printf("1 GB: malloc %.2f ms, free %.2f ms\n", allocated - start, milliseconds() - allocated);
  }
}

int main(int count, char** arguments)
{
  const char* what = count > 1 ? arguments[1] : "";
  event = CreateEventA(NULL, FALSE, FALSE, NULL);
  if (!strcmp(what, "times"))
  {
    measure();
    return 0;
  }
  if (!strcmp(what, "free"))
  {
    int* block = kpp_tsan_malloc(100);
    runUnordered(write, block);
    kpp_tsan_free(block);
    return 0;
  }
  if (!strcmp(what, "moved"))
  {
    int* block = kpp_tsan_malloc(100);
    void* moved = block;
    runUnordered(grow, &moved);
    int seen = block[3];
    return seen == 12345;
  }
  if (!strcmp(what, "twice"))
  {
    int* block = kpp_tsan_malloc(100);
    kpp_tsan_free(block);
    kpp_tsan_free(block);
    return 0;
  }
  if (!strcmp(what, "inside"))
  {
    int* block = NULL;
    for (int i = 0; i < 100000; ++i)
      block = kpp_tsan_malloc(48);
    runUnordered(write, block + 5);
    block[5] = 2;
    return 0;
  }

  int* numbers = kpp_tsan_calloc(10, sizeof(int));
  int sum = 0;
  for (int i = 0; i < 10; ++i)
    sum += numbers[i], numbers[i] = i;
  numbers = kpp_tsan_realloc(numbers, 100000 * sizeof(int));
  numbers[99999] = 7;
  printf("%d %d %d\n", sum, numbers[9], numbers[99999]);
  numbers = kpp_tsan_realloc(numbers, 2 * sizeof(int));
  int second = numbers[1]; // (clang evaluates a call's arguments from the last to the first for msvc)
  printf("%d %d\n", second, kpp_tsan_realloc(numbers, 0) == NULL);
  int* aligned = kpp_tsan__aligned_malloc(100, 256);
  aligned[24] = 5;
  aligned = kpp_tsan__aligned_realloc(aligned, 100000, 256);
  printf("%d %d\n", (int)((size_t)aligned % 256), aligned[24]);
  kpp_tsan__aligned_free(aligned);
  char* text = kpp_tsan__strdup("a copy");
  wchar_t* wide = kpp_tsan__wcsdup(L"wide");
  printf("%s %ls\n", text, wide);
  kpp_tsan_free(text);
  kpp_tsan_free(wide);
  kpp_tsan_free(NULL);
  kpp_tsan_free(kpp_tsan_malloc(0));

  SetLastError(42);
  kpp_tsan_free(kpp_tsan_malloc(1000000));
  DWORD error = GetLastError();
  printf("%lu %d %d\n", error, kpp_tsan_malloc((size_t)-100) == NULL, kpp_tsan_calloc((size_t)1 << 62, 8) == NULL);

  // Blocks of one side freed by the other, over and over at the same addresses.
  for (int i = 0; i < 1000; ++i)
  {
    int* theirs = malloc(64 + i % 7 * 1000);
    kpp_tsan_free(theirs);
    int* ours = kpp_tsan_malloc(64 + i % 5 * 1000);
    runJoined(write, ours);
    free(ours);
    ours = kpp_tsan_malloc(64);
    ours[0] = i;
    if (i % 2)
      runJoined(release, ours);
    else
      kpp_tsan_free(ours);
  }
  printf("done\n");
  return 0;
}
