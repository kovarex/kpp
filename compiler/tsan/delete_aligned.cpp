// `operator delete` of a type with an alignment of its own, for ThreadSanitizer's runtime: beside the plain one, which a library
// may replace without this one.
#ifdef _MSC_VER
// (not <new>, which refuses a clang older than Visual C++'s library asks for)
namespace std
{
enum class align_val_t : __SIZE_TYPE__ {};
}

extern "C" void kpp_tsan__aligned_freeOfC(void* block);

void operator delete(void* block, std::align_val_t) noexcept { kpp_tsan__aligned_freeOfC(block); }
#endif
