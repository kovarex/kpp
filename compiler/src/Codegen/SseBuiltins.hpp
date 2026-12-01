// struct Emitter's members: SSE intrinsics and MSVC builtins: the declarations, part of the
// struct's body, included in it in Codegen/Emitter.hpp; the definitions in SseBuiltins.cpp
// (codegen.cpp split, stage 2, 2026-11-05, moved without a change).
    // SSE intrinsics: _mm_* functions and _MM_SHUFFLE macros.
    // They are not declared; the codegen emits LLVM IR directly for each one.

    // The LLVM vector type for an SSE suffix: ps = <4 x float>, pd = <2 x double>,
    // si128/epi32/epu32/epi8 = <4 x i32> (or <2 x i64>, <16 x i8> as needed).
    const Ty* sseTypeByName(const std::string& name);

    // A SIMD vector argument as a register value of vecTy. A vector value is a register like a
    // scalar (bitcast when its lanes differ: an __m128i of <4 x i32> where <16 x i8> is wanted);
    // an SSE wrapper class (float32x4, float64x2, int32x4) gives its first field.
    std::string sseArg(Expr* arg, const Ty* vecTy, Node* at);

    // Evaluate a scalar argument (float, double, int32_t) as a register value.
    std::string sseScalar(Expr* arg, const Ty* scalarTy, Node* at);

    // Declare an LLVM intrinsic if not already declared, and return its name.
    std::string sseIntrinsic(const std::string& name, const std::string& retTy, const std::string& paramTys);

    // Emit a binary SSE operation: fadd, fsub, fmul, fdiv, add, sub for vectors.
    std::string sseBinOp(const std::string& op, const std::string& tyStr, const std::string& a, const std::string& b);

    // Emit an LLVM call.
    std::string sseCall(const std::string& intrinsic, const std::string& retTy, const std::string& args);

    // A vector result: its register, as any value of a scalar type is (it was a slot's address, which
    // a local or a parameter of type __m128 then stored as the vector itself).
    Value sseResult(const std::string& reg, const Ty* vecTy, Node*);

    // An SSE operation's immediate operand: a constant, or the macros `_MM_SHUFFLE(z, y, x, w)` and
    // `_MM_SHUFFLE2(x, y)`, which the import does not have (function-like) and evalConst cannot call.
    std::optional<int64_t> sseImmediate(Expr* e);

    // An SSE intrinsic's value (sseX86's), and an error for a target with no SSE (arm64): no
    // stand-in of another instruction set's, which a program of the target's says itself (the game's
    // HAS_SSE2 off).
    std::optional<Value> sseBuiltin(NameExpr* n, CallExpr* c);
    std::optional<Value> sseX86(NameExpr* n, CallExpr* c);

    // The SSE operations sseBuiltin does not have: on 8-, 16- and 64-bit lanes, on the lowest lane
    // only (_ss, _sd), packs, saturating and horizontal ones, the set, load and store forms and the
    // conversions. An integer result is an __m128i (<4 x i32>), its lanes bitcast back; nothing for
    // a name that is none of them.
    std::optional<Value> sseMore(const std::string& name, CallExpr* c);

    // MMX's operations on __m64 (kpp's: two int32 lanes) and SSE's halves of an __m128 through an __m64 pointer
    // (_mm_storel_pi and its kin), as LLVM vector operations on the 64 bits; nothing for a name that is none of them.
    std::optional<Value> mmx(const std::string& name, CallExpr* c);

    // AVX's and AVX2's operations on __m256i (_mm256_ names; kpp's __m256i is eight int32 lanes, as __m128i is four), as
    // clang's headers build them, in a function whose target attribute gives it their instruction set; an error for
    // another _mm256_ name, whose header body is clang's builtins.
    std::optional<Value> avx(const std::string& name, CallExpr* c);

    // GCC's target attribute (FunctionDecl::target) as the definition's LLVM attribute, `"target-features"="+ssse3" `
    // (empty for a function without one): GCC's names of x86's instruction sets are LLVM's features ("sse4.1", "avx2",
    // clang's headers' "no-evex512"; "sse4" is SSE4.2, "no-sse4" no SSE4.1, as clang has them). An error for a name x86
    // has not and for arch= and tune=; nothing on arm64, as clang ignores x86's names there.
    std::string targetFeatures(FunctionDecl* f);
    // The rung of x86's vector instruction sets that a target attribute (its text interned, UINT32_MAX for none) gives
    // a function, each rung having those below it: 2 SSE2 (x86-64's own), 3 SSE3, 4 SSSE3, 5 SSE4.1, 6 SSE4.2, 7 AVX,
    // 8 AVX2, 9 AVX-512.
    int x86Level(uint32_t target);
    // An error unless the function being emitted (currentTarget) has the operation's instruction set, the rung `level`,
    // as clang's ("always_inline function '_mm_shuffle_epi8' requires target feature 'ssse3'"): LLVM selects none of
    // its instructions in a function without it.
    void requireX86(int level, const std::string& operation, Node* at);
    // Whether LLVM IR text names a 256-bit vector type (`<8 x i32>`, `<32 x i8>`, `<4 x double>`): an __m256i, __m256
    // or __m256d given or returned by value where it is a call's or a definition's. Without AVX a function passes one
    // in two SSE registers, with AVX in one, so a function that does is one with AVX (avxPassing), as clang asks
    // ("AVX vector argument of type '__m256i' without 'avx' enabled changes the ABI").
    static bool wideVectorIn(std::string_view text);
    // The error for a 256-bit vector given or returned by value in a function without AVX (target): at a call in it
    // (call) or at its definition.
    void avxPassing(uint32_t target, Node* at, bool call);

    // MSVC's intrin.h (and stdlib.h) functions that are instructions: _BitScanReverse and
    // _BitScanForward (32 and 64 bits), __cpuid and __cpuidex, the byte swaps, the rotations,
    // __popcnt, __debugbreak and _ReturnAddress, as MSVC and clang-cl emit them. Nothing for other names.
    std::optional<Value> msvcBuiltin(NameExpr* n, CallExpr* c);

    // GCC's builtins that C code calls, which the import declares (clang declares them itself, so no
    // header does): __builtin_clz, __builtin_ctz and __builtin_popcount on unsigned int, unsigned
    // long (the target's C long) and unsigned long long, __builtin_bswap16, 32 and 64,
    // __builtin_expect, __builtin_prefetch, __builtin_alloca, __builtin_debugtrap, __builtin_memcpy, __builtin_memmove
    // and __builtin_memset, as clang emits them.
    // Nothing for other names.
    std::optional<Value> gccBuiltin(NameExpr* n, CallExpr* c);

    // GCC's atomic builtins (gcc_atomics.hpp), which no declaration names: the __sync_ and __atomic_ operations on an
    // integer or a pointer, as clang emits them. Nothing for other names; an error for another __sync_ or __atomic_ one.
    std::optional<Value> atomicBuiltin(NameExpr* n, CallExpr* c);

    // GCC's overflow builtins (gcc_atomics.hpp's gccOverflow), which no declaration names either: __builtin_add_overflow,
    // __builtin_sub_overflow and __builtin_mul_overflow of two integers into the one the third argument points to, as
    // clang emits them. Nothing for other names.
    std::optional<Value> overflowBuiltin(NameExpr* n, CallExpr* c);

