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

    // SSE's control register from an integer (its register or constant), through memory as _mm_getcsr reads it.
    Value sseSetControl(const std::string& bits);

    // xmmintrin.h's `_MM_TRANSPOSE4_PS(row0, row1, row2, row3)`, a macro of statements: the four rows' columns written
    // into them.
    Value sseTranspose(CallExpr* c);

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

    // MMX's operations on __m64 (one int64, clang's `long long __attribute__((vector_size(8)))`), as LLVM vector
    // operations on its 64 bits as 8, 4, 2 or 1 lanes; nothing for a name that is none of them.
    std::optional<Value> mmx(const std::string& name, CallExpr* c);

    // AVX's and AVX2's operations on __m256i (_mm256_ names; kpp's __m256i is eight int32 lanes, as __m128i is four), as
    // clang's headers build them, in a function whose target attribute gives it their instruction set; an error for
    // another _mm256_ name, whose header body is clang's builtins.
    std::optional<Value> avx(const std::string& name, CallExpr* c);

    // An SSE operation's instruction of an extension beyond x86-64's baseline, as LLVM names it ("ssse3", "sse4.1",
    // "aes", "sha", "waitpkg"): the function being emitted is compiled for it (targetFeatures), as MSVC compiles any
    // intrinsic anywhere; whether the processor has it is the program's to ask (cpuid). An operation LLVM builds from
    // the baseline's instructions (a shuffle, a widening, an absolute value) needs none.
    void sseExtension(const char* feature) { targetFeatures.insert(feature); }
    // GCC's target attribute of the definition being emitted (FunctionDecl::target), added to its features
    // (targetFeatures): GCC's names of x86's instruction sets are LLVM's features ("sse4.1", "avx2", clang's headers'
    // "no-evex512", kept as "-evex512"; "sse4" is SSE4.2, "no-sse4" no SSE4.1, as clang has them). An error for a name x86
    // has not and for arch= and tune=; nothing on arm64, as clang ignores x86's names there.
    void targetAttribute(FunctionDecl* f);
    // The rung of x86's vector instruction sets that a target attribute (its text interned, UINT32_MAX for none) gives
    // a function, each rung having those below it: 2 SSE2 (x86-64's own), 3 SSE3, 4 SSSE3, 5 SSE4.1, 6 SSE4.2, 7 AVX,
    // 8 AVX2, 9 AVX-512.
    int x86Level(uint32_t target);
    // An error unless the function being emitted (currentTarget) has an AVX operation's instruction set, the rung `level`
    // (7 AVX, 8 AVX2), by its target attribute, as clang's ("always_inline function '_mm256_add_epi32' requires target
    // feature 'avx2'"): a function's AVX is how it passes a 256-bit vector, which a caller knows from its declaration
    // (avxCall), so an AVX operation does not give its function the instruction set as an SSE extension's does.
    void requireX86(int level, const std::string& operation, Node* at);
    // Whether LLVM IR text names a 256-bit vector type (`<8 x i32>`, `<32 x i8>`, `<4 x double>`): an __m256i, __m256
    // or __m256d given or returned by value where it is a call's.
    static bool wideVectorIn(std::string_view text);
    // A call (callee: its text, emitCall's) that gives or returns a 256-bit vector by value: an error unless the
    // function called has AVX as the caller has, or neither has (calleeAvx), as clang's "AVX vector argument of type
    // '__m256i' without 'avx' enabled changes the ABI": AVX passes it in one register and SSE in two, so the callee
    // would read it where the caller did not put it. A call through a pointer or a virtual function, whose callee's
    // instruction sets kpp cannot tell, is an error.
    void avxCall(const std::string& callee, Node* at);

    // MSVC's intrin.h (and stdlib.h) functions that are instructions: _BitScanReverse and
    // _BitScanForward (32 and 64 bits), __cpuid and __cpuidex, the byte swaps, the rotations,
    // __popcnt, __debugbreak and _ReturnAddress, the 128-bit products (_umul128, _mul128, __umulh, __mulh) and the
    // segment reads (__readgsbyte ... __readgsqword, __readfs*), as MSVC and clang-cl emit them. Nothing for other
    // names.
    std::optional<Value> msvcBuiltin(NameExpr* n, CallExpr* c);

    // GCC's builtins that C code calls, which the import declares (clang declares them itself, so no
    // header does): __builtin_clz, __builtin_ctz and __builtin_popcount on unsigned int, unsigned
    // long (the target's C long) and unsigned long long, __builtin_bswap16, 32 and 64,
    // __builtin_expect, __builtin_prefetch, __builtin_alloca and __builtin_alloca_with_align, __builtin_debugtrap,
    // __builtin_memcpy, __builtin_memmove
    // and __builtin_memset, as clang emits them, and __builtin_constant_p, as clang decides it without optimizing.
    // Nothing for other names.
    std::optional<Value> gccBuiltin(NameExpr* n, CallExpr* c);

    // GCC's atomic builtins (gcc_atomics.hpp), which no declaration names: the __sync_ and __atomic_ operations on an
    // integer or a pointer, as clang emits them. Nothing for other names; an error for another __sync_ or __atomic_ one.
    std::optional<Value> atomicBuiltin(NameExpr* n, CallExpr* c);

    // GCC's overflow builtins (gcc_atomics.hpp's gccOverflow), which no declaration names either: __builtin_add_overflow,
    // __builtin_sub_overflow and __builtin_mul_overflow of two integers into the one the third argument points to, as
    // clang emits them. Nothing for other names.
    std::optional<Value> overflowBuiltin(NameExpr* n, CallExpr* c);

    // clang's type-generic builtins (gcc_atomics.hpp's gccGeneric), which no declaration names either: __builtin_clzg,
    // __builtin_ctzg and __builtin_popcountg of an unsigned integer, and __builtin_assume. Nothing for other names.
    std::optional<Value> genericBuiltin(NameExpr* n, CallExpr* c);

    // cpuid.h's macros __cpuid(leaf, a, b, c, d) and __cpuid_count(leaf, subleaf, a, b, c, d) (gcc_atomics.hpp's
    // gccCpuid), which no declaration names: the cpuid instruction, its eax, ebx, ecx and edx stored into the four
    // variables, as the macros' inline assembly does. Nothing for other names.
    std::optional<Value> cpuidMacro(NameExpr* n, CallExpr* c);

