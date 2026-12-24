#pragma once
// The SSE operations clang's intrinsics headers define as macros, since an operand must be a
// constant (_mm_shuffle_ps's mask): no C import declares them, the code generator builds each by its
// name (Codegen/SseBuiltins.cpp), and the walker types a call to one by the type its macro's cast
// gives, as C++ types it (`(__m128)__builtin_ia32_shufps(...)`), so that a call's other parts see it:
// an overload chosen by it, a template argument deduced from it, a class made of it by its
// constructor. These are the macros of clang 19's xmmintrin.h, emmintrin.h, pmmintrin.h (SSE3),
// tmmintrin.h (SSSE3), smmintrin.h (SSE4.1, and SSE4.2's string comparisons), __wmmintrin_aes.h and shaintrin.h that the code generator builds; the walker
// leaves every `_mm_` and `_MM_` name undeclared without an error, and one the code generator does not
// build is its error.
#include <cstdint>
#include <string_view>

#include "TypeTable.hpp"

// The bits of SSE's control register that a macro `_MM_GET_X()` reads and `_MM_SET_X(x)` writes (xmmintrin.h's exceptions,
// rounding and flush to zero, pmmintrin.h's denormals read as zero): X's mask in those headers, 0 for another name.
inline uint32_t sseControlMask(std::string_view name)
{
  if (!name.starts_with("_MM_GET_") && !name.starts_with("_MM_SET_"))
    return 0;
  name.remove_prefix(8);
  return name == "EXCEPTION_STATE"       ? 0x003f
         : name == "EXCEPTION_MASK"      ? 0x1f80
         : name == "ROUNDING_MODE"       ? 0x6000
         : name == "FLUSH_ZERO_MODE"     ? 0x8000
         : name == "DENORMALS_ZERO_MODE" ? 0x0040
                                         : 0;
}

// The result type of a call to the SSE macro named name, or null when it is none of them.
inline const Ty* sseMacroResult(std::string_view name, TypeTable& types)
{
  const Ty* m128 = types.vectorType(types.floatType(32), 4);  // __m128 (GlobalScope's builtin names)
  const Ty* m128d = types.vectorType(types.floatType(64), 2); // __m128d
  const Ty* m128i = types.vectorType(types.intType(32), 4);   // __m128i
  if (name == "_mm_shuffle_ps" || name == "_mm_load_ps1" || name == "_mm_round_ps" || name == "_mm_floor_ps" ||
      name == "_mm_ceil_ps" || name == "_mm_blend_ps" || name == "_mm_insert_ps" || name == "_mm_round_ss" ||
      name == "_mm_floor_ss" || name == "_mm_ceil_ss" || name == "_mm_dp_ps" || name == "_mm_cmp_ps" || name == "_mm_cmp_ss")
    return m128;
  if (name == "_mm_shuffle_pd" || name == "_mm_load_pd1" || name == "_mm_loaddup_pd" || name == "_mm_round_pd" ||
      name == "_mm_floor_pd" || name == "_mm_ceil_pd" || name == "_mm_blend_pd" || name == "_mm_round_sd" ||
      name == "_mm_floor_sd" || name == "_mm_ceil_sd" || name == "_mm_dp_pd" || name == "_mm_cmp_pd" || name == "_mm_cmp_sd")
    return m128d;
  if (name == "_mm_shuffle_epi32" || name == "_mm_shufflelo_epi16" || name == "_mm_shufflehi_epi16" || name == "_mm_slli_si128" ||
      name == "_mm_bslli_si128" || name == "_mm_srli_si128" || name == "_mm_bsrli_si128" || name == "_mm_alignr_epi8" ||
      name == "_mm_blend_epi16" || name == "_mm_mpsadbw_epu8" || name == "_mm_insert_epi16" || name == "_mm_insert_epi8" ||
      name == "_mm_insert_epi32" || name == "_mm_insert_epi64" || name == "_mm_aeskeygenassist_si128" ||
      name == "_mm_sha1rnds4_epu32" || name == "_mm_clmulepi64_si128" || name == "_mm_cmpistrm" ||
      name == "_mm_cmpestrm")
    return m128i;
  if (name == "_mm_extract_epi16" || name == "_mm_extract_epi8" || name == "_mm_extract_epi32" || name == "_mm_extract_ps" ||
      name == "_MM_SHUFFLE" || name == "_MM_SHUFFLE2")
    return types.intType(32);
  if (name == "_mm_test_all_zeros" || name == "_mm_test_mix_ones_zeros" || name == "_mm_test_all_ones")
    return types.intType(32); // (int): SSE4.1's ptest, _mm_testz_si128's and the others' flags
  if (name.size() == 12 && (name.starts_with("_mm_cmpistr") || name.starts_with("_mm_cmpestr")) &&
      std::string_view("iacosz").find(name[11]) != std::string_view::npos)
    return types.intType(32); // (int): the index of a match, or a flag of the comparison
  if (name == "_mm_extract_epi64")
    return types.intType(64); // (long long)
  if (sseControlMask(name)) // `_mm_getcsr() & _MM_ROUND_MASK`: unsigned int; `_mm_setcsr(...)`: void
    return name.starts_with("_MM_GET_") ? types.intType(32, true) : types.voidType();
  if (name == "_mm_prefetch" || name == "_MM_TRANSPOSE4_PS")
    return types.voidType(); // __builtin_prefetch's; a macro of statements
  return nullptr;
}
