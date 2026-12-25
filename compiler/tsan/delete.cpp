// `operator delete` of a Windows program's C++ libraries, for ThreadSanitizer's runtime. Visual C++'s is in its C runtime,
// whose own `free` the program's link leaves alone, so this replaces it, as a program may; its other forms call this one. In a
// file of its own, which the linker takes only for a library that deletes and where no library replaces it itself.
// (windows-gnu's is in libc++, whose copy calls the runtime's functions)
#ifdef _MSC_VER
extern "C" void kpp_tsan_freeOfC(void* block);

void operator delete(void* block) noexcept { kpp_tsan_freeOfC(block); }
#endif
