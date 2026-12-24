#pragma once
// GCC's atomic builtins, the __sync_ and __atomic_ functions that C code calls on an integer or a pointer (SDL3's
// SDL_atomic.c and SDL_spinlock.c on Linux, where its MSVC build calls _InterlockedCompareExchange and its kin):
// clang declares them itself, generic, as no C declaration could (their operands are of the type the first
// argument points to), so no header does. The walker leaves every `__sync_` and `__atomic_` name undeclared without
// an error and types a call to one of these by what it gives; the code generator builds each
// (Codegen/SseBuiltins.cpp's atomicBuiltin), and one it does not build is its error.
#include <string_view>

enum class GccAtomic
{
  None,    // no GCC atomic builtin of these
  Operand, // the value of the type the first argument points to (__sync_fetch_and_add, __atomic_load_n)
  Bool,    // whether it did (__sync_bool_compare_and_swap, __atomic_compare_exchange_n, __atomic_test_and_set)
  Void     // nothing (__sync_lock_release, __atomic_store_n, the generic __atomic_load, the fences)
};

// What a call to the GCC atomic builtin named name gives.
inline GccAtomic gccAtomic(std::string_view name)
{
  for (std::string_view op : {"add", "sub", "or", "and", "xor", "nand"})
  {
    // __sync_fetch_and_add, __sync_add_and_fetch, __atomic_fetch_add, __atomic_add_fetch
    for (std::string_view prefix : {"__sync_fetch_and_", "__atomic_fetch_"})
      if (name.size() == prefix.size() + op.size() && name.starts_with(prefix) && name.ends_with(op))
        return GccAtomic::Operand;
    for (std::string_view prefix : {"__sync_", "__atomic_"})
      if (std::string_view suffix = prefix == "__sync_" ? "_and_fetch" : "_fetch";
          name.size() == prefix.size() + op.size() + suffix.size() && name.starts_with(prefix) && name.ends_with(suffix) &&
          name.substr(prefix.size(), op.size()) == op)
        return GccAtomic::Operand;
  }
  if (name == "__sync_val_compare_and_swap" || name == "__sync_lock_test_and_set" || name == "__atomic_load_n" ||
      name == "__atomic_exchange_n")
    return GccAtomic::Operand;
  if (name == "__sync_bool_compare_and_swap" || name == "__atomic_compare_exchange_n" || name == "__atomic_compare_exchange" ||
      name == "__atomic_test_and_set" || name == "__atomic_always_lock_free" || name == "__atomic_is_lock_free")
    return GccAtomic::Bool;
  // (and the generic forms of load, store and exchange, which take the values' addresses: OpenSSL's threads_pthread.c's
  // `__atomic_load(val, ret, __ATOMIC_ACQUIRE)`)
  if (name == "__sync_lock_release" || name == "__sync_synchronize" || name == "__atomic_store_n" || name == "__atomic_clear" ||
      name == "__atomic_thread_fence" || name == "__atomic_signal_fence" || name == "__atomic_load" || name == "__atomic_store" ||
      name == "__atomic_exchange")
    return GccAtomic::Void;
  return GccAtomic::None;
}

// GCC's overflow builtins, __builtin_add_overflow, __builtin_sub_overflow and __builtin_mul_overflow, which C code calls
// to check a size (SDL3's SDL_stdinc.h): generic too, over their two operands' integer types and the one the third
// argument points to, where the result goes. The walker leaves the names undeclared without an error and types a call
// as bool, whether the result did not fit; the code generator builds it (Codegen/SseBuiltins.cpp's overflowBuiltin).
inline bool gccOverflow(std::string_view name)
{
  return name == "__builtin_add_overflow" || name == "__builtin_sub_overflow" || name == "__builtin_mul_overflow";
}

// clang's type-generic builtins: __builtin_clzg, __builtin_ctzg and __builtin_popcountg of an unsigned integer of any
// width, an int, the first two with a second argument, an int, that a zero gives (abseil's numeric/internal/bits.h under
// `#if ABSL_HAVE_BUILTIN(__builtin_clzg)`), and __builtin_assume(condition), void (abseil's ABSL_ASSUME under NDEBUG). No C
// declaration types the first three, and clang declares the fourth itself, so no header does: the walker leaves the names
// undeclared without an error and types a call by what it gives; the code generator builds it (Codegen/SseBuiltins.cpp's
// genericBuiltin), and the interpreter evaluates it.
enum class GccGeneric
{
  None, // no such builtin
  Int,  // __builtin_clzg, __builtin_ctzg, __builtin_popcountg
  Void  // __builtin_assume
};

inline GccGeneric gccGeneric(std::string_view name)
{
  if (name == "__builtin_clzg" || name == "__builtin_ctzg" || name == "__builtin_popcountg")
    return GccGeneric::Int;
  return name == "__builtin_assume" ? GccGeneric::Void : GccGeneric::None;
}

// cpuid.h's macros __cpuid(leaf, a, b, c, d) and __cpuid_count(leaf, subleaf, a, b, c, d) of GCC and clang, inline
// assembly that stores the cpuid instruction's eax, ebx, ecx and edx into the four variables given (Unreal's Unix code
// reads its processor's features and brand with them): the C import has no function-like macro, so no declaration
// names them. The walker leaves the names undeclared without an error and types a call as void; the code generator
// builds it (Codegen/SseBuiltins.cpp's cpuidMacro). MSVC's two-argument __cpuid is intrin.h's declaration.
inline bool gccCpuid(std::string_view name) { return name == "__cpuid" || name == "__cpuid_count"; }
