// struct Emitter's members: SSE intrinsics and MSVC builtins; their declarations in
// SseBuiltins.hpp, part of the struct's body in Codegen/Emitter.hpp. A translation unit of its own
// since 2026-11-05 (codegen.cpp split, stage 2), moved without a change.
#include "Emitter.hpp"
#include "../gcc_atomics.hpp"
#include "../sse_macros.hpp"

auto codegen::Emitter::sseTypeByName(const std::string& name) -> const Ty*
{
  if (name.ends_with("_ps")) return types.vectorType(types.floatType(32), 4);
  if (name.ends_with("_pd")) return types.vectorType(types.floatType(64), 2);
  if (name.ends_with("_si128")) return types.vectorType(types.intType(32), 4);
  if (name.ends_with("_epi32") || name.ends_with("_epu32")) return types.vectorType(types.intType(32), 4);
  if (name.ends_with("_epi64")) return types.vectorType(types.intType(64), 2);
  if (name.ends_with("_epi8")) return types.vectorType(types.intType(8), 16);
  return nullptr;
}

auto codegen::Emitter::sseArg(Expr* arg, const Ty* vecTy, Node* at) -> std::string
{
  Value v = rvalue(arg);
  const Ty* vt = v.ty ? types.unqualified(types.stripRef(v.ty)) : nullptr;
  if (vt && vt->kind == TyKind::Class)
  {
    // By the class's conversion to the register's type, as the headers' macros cast an operand (`(__m128)(X)`): an integer
    // register is an __m128i or __m256i, whatever lanes the operation works on.
    const Ty* element = types.unqualified(vecTy->inner);
    const Ty* reg = element->kind == TyKind::Int ? types.vectorType(types.intType(32), element->bits * vecTy->count / 32) : vecTy;
    if (!conversionOperator(conversionObject(v), reg, at, nullptr, true))
      error(at, "an SSE operation on " + types.toString(vt, &symbols) + ", a class without a conversion to " + types.toString(reg, &symbols));
    v = explicitConvert(v, reg, at);
    vt = types.unqualified(types.stripRef(v.ty));
  }
  if (!vt || vt->kind != TyKind::Vector)
    unsupported(at, "an SSE operation on " + (vt ? types.toString(vt, &symbols) : std::string("an operand without a type")) + ", which is not a vector");
  if (llType(vt, at) == llType(vecTy, at))
    return v.text;
  std::string r = newTemp();
  append(fn, "  ", r, " = bitcast ", llType(vt, at), " ", v.text, " to ", llType(vecTy, at), "\n");
  return r;
}

auto codegen::Emitter::sseScalar(Expr* arg, const Ty* scalarTy, Node* at) -> std::string
{
  Value v = rvalue(arg);
  return convert(v, scalarTy, at).text;
}

auto codegen::Emitter::sseIntrinsic(const std::string& name, const std::string& retTy, const std::string& paramTys) -> std::string
{
  std::string full = "@" + name;
  if (declaredNames.claim(full))
    append(decls, "declare ", retTy, " ", full, "(", paramTys, ")\n");
  return full;
}

auto codegen::Emitter::sseBinOp(const std::string& op, const std::string& tyStr, const std::string& a, const std::string& b) -> std::string
{
  std::string r = newTemp();
  append(fn, "  ", r, " = ", op, " ", tyStr, " ", a, ", ", b, "\n");
  return r;
}

auto codegen::Emitter::sseCall(const std::string& intrinsic, const std::string& retTy, const std::string& args) -> std::string
{
  std::string r = newTemp();
  append(fn, "  ", r, " = call ", retTy, " ", intrinsic, "(", args, ")\n");
  return r;
}

auto codegen::Emitter::sseResult(const std::string& reg, const Ty* vecTy, Node*) -> Value
{
  return {reg, vecTy, false};
}

auto codegen::Emitter::sseImmediate(Expr* e) -> std::optional<int64_t>
{
  while (e && e->kind == NodeKind::ParenExpr)
    e = static_cast<ParenExpr*>(e)->inner;
  if (e && e->kind == NodeKind::CallExpr && static_cast<CallExpr*>(e)->callee->kind == NodeKind::NameExpr)
  {
    auto* call = static_cast<CallExpr*>(e);
    auto* callee = static_cast<NameExpr*>(call->callee);
    std::string name = callee->name.parts.size() == 1 ? sym(callee->name.parts[0].symbol) : std::string();
    if ((name == "_MM_SHUFFLE" && call->args.size() == 4) || (name == "_MM_SHUFFLE2" && call->args.size() == 2))
    {
      int64_t value = 0;
      for (Expr* a : call->args)
      {
        std::optional<int64_t> part = sseImmediate(a);
        if (!part)
          return std::nullopt;
        value = (value << (name == "_MM_SHUFFLE" ? 2 : 1)) | *part;
      }
      return value;
    }
  }
  return evalConst(e, 0);
}

namespace
{
// GCC's names of x86's instruction sets that clang's target attribute takes, each LLVM's feature of that name, with
// the rung of the vector ladder (Emitter::x86Level) it gives: 1 SSE ... 9 AVX-512, 0 none of it. The ladder's own rungs
// (`ladder`) are what a `no-` takes away with those above them; another's `no-` takes nothing of the ladder (no-aes
// leaves SSE2), but FMA's and F16C's AVX-512's, which has them.
struct X86Feature
{
  std::string_view name;
  int rung = 0;
  bool ladder = false;
};
constexpr X86Feature x86Features[] = {
  {"sse", 1, true}, {"sse2", 2, true}, {"sse3", 3, true}, {"ssse3", 4, true}, {"sse4.1", 5, true}, {"sse4.2", 6, true},
  {"avx", 7, true}, {"avx2", 8, true}, {"avx512f", 9, true},
  // (what each has of the ladder: FMA, F16C, VAES and VPCLMULQDQ have AVX, the AVX-VNNI kin AVX2, SSE4A SSE3)
  {"fma", 7}, {"f16c", 7}, {"vaes", 7}, {"vpclmulqdq", 7}, {"fma4", 7}, {"xop", 7}, {"sm3", 7}, {"sse4a", 3},
  {"avxvnni", 8}, {"avxifma", 8}, {"avxneconvert", 8}, {"avxvnniint8", 8}, {"avxvnniint16", 8}, {"sha512", 8}, {"sm4", 8},
  {"aes", 2}, {"pclmul", 2}, {"sha", 2}, {"gfni", 2}, {"kl", 2}, {"widekl", 2},
  {"avx512bw", 9}, {"avx512cd", 9}, {"avx512dq", 9}, {"avx512vl", 9}, {"avx512ifma", 9}, {"avx512vbmi", 9}, {"avx512vbmi2", 9},
  {"avx512vnni", 9}, {"avx512bitalg", 9}, {"avx512vpopcntdq", 9}, {"avx512bf16", 9}, {"avx512fp16", 9}, {"avx512vp2intersect", 9},
  {"mmx"}, {"evex512"}, {"adx"}, {"bmi"}, {"bmi2"}, {"lzcnt"}, {"popcnt"}, {"movbe"}, {"crc32"}, {"cx16"}, {"fxsr"}, {"xsave"},
  {"xsavec"}, {"xsaveopt"}, {"xsaves"}, {"rdrnd"}, {"rdseed"}, {"fsgsbase"}, {"clflushopt"}, {"clwb"}, {"clzero"}, {"prfchw"},
  {"rtm"}, {"tbm"}, {"lwp"}, {"mwaitx"}, {"sahf"}, {"pku"}, {"rdpid"}, {"shstk"}, {"waitpkg"}, {"movdiri"}, {"movdir64b"},
  {"serialize"}, {"tsxldtrk"}, {"uintr"}, {"hreset"}, {"cldemote"}, {"enqcmd"}, {"invpcid"}, {"pconfig"}, {"ptwrite"},
  {"rdpru"}, {"sgx"}, {"wbnoinvd"}, {"amx-tile"}, {"amx-int8"}, {"amx-bf16"}, {"amx-fp16"}, {"amx-complex"}, {"prefetchi"},
  {"raoint"}, {"usermsr"}, {"cmpccxadd"},
};

// A target attribute's text read: its LLVM features ("+sse4.2,-evex512") and the rung of the ladder they give, from
// x86-64's SSE2; or why it is none.
struct X86Target
{
  std::string features;
  int level = 2;
  std::string error;
};

X86Target readX86Target(std::string_view text)
{
  X86Target t;
  for (size_t from = 0; from <= text.size();)
  {
    size_t end = std::min(text.find(',', from), text.size());
    std::string_view item = text.substr(from, end - from);
    from = end + 1;
    if (item.starts_with("arch=") || item.starts_with("tune=") || item.starts_with("fpmath=") || item == "default")
    {
      t.error = "GCC's target attribute's \"" + std::string(item) + "\" is not supported: kpp takes the instruction sets by name "
                "(\"avx2,fma\")";
      return t;
    }
    bool off = item.starts_with("no-");
    std::string_view name = off ? item.substr(3) : item;
    if (name == "sse4") // (clang's: SSE4.2, and no-sse4 takes SSE4.1 away)
      name = off ? "sse4.1" : "sse4.2";
    const X86Feature* found = nullptr;
    for (const X86Feature& f : x86Features)
      if (f.name == name)
        found = &f;
    if (!found)
    {
      t.error = "GCC's target attribute names \"" + std::string(item) + "\", which is none of x86's instruction sets kpp knows";
      return t;
    }
    t.features += (t.features.empty() ? std::string() : std::string(",")) + (off ? "-" : "+") + std::string(name);
    if (!off)
      t.level = std::max(t.level, found->rung);
    else if (found->ladder)
      t.level = std::min(t.level, found->rung - 1);
    else if (name == "fma" || name == "f16c")
      t.level = std::min(t.level, 8);
  }
  return t;
}

constexpr const char* x86Rungs[][2] = {{"", ""},          {"SSE", "sse"},         {"SSE2", "sse2"}, {"SSE3", "sse3"},
                                       {"SSSE3", "ssse3"}, {"SSE4.1", "sse4.1"},   {"SSE4.2", "sse4.2"}, {"AVX", "avx"},
                                       {"AVX2", "avx2"},   {"AVX-512", "avx512f"}};
}

auto codegen::Emitter::targetAttribute(FunctionDecl* f) -> void
{
  // (on arm64 none: clang ignores x86's names there with a warning, and a function's code has no x86 instruction there;
  // the game's zstd has its bmi2 functions on Linux, whatever the processor)
  if (f->target == UINT32_MAX || sh.target.arm64())
    return;
  X86Target t = readX86Target(sym(f->target));
  if (!t.error.empty())
    fail(f, t.error);
  for (size_t from = 0; from < t.features.size();)
  {
    size_t end = std::min(t.features.find(',', from), t.features.size());
    std::string feature = t.features.substr(from, end - from); // ("+sse4.2", "-evex512": a `no-` one kept with its sign)
    targetFeatures.insert(feature[0] == '+' ? feature.substr(1) : feature);
    from = end + 1;
  }
}

auto codegen::Emitter::x86Level(uint32_t target) -> int
{
  return target == UINT32_MAX ? 2 : readX86Target(sym(target)).level;
}

auto codegen::Emitter::requireX86(int level, const std::string& operation, Node* at) -> void
{
  // (an AVX operation's alone: an SSE extension's gives its function the instruction set, sseExtension)
  if (x86Level(currentTarget) >= level || sh.target.arm64()) // (on arm64 sseBuiltin's error: no x86 operation there)
    return;
  fail(at, operation + " is " + x86Rungs[level][0] + "'s, which this function has not: give it GCC's __attribute__((target(\"" +
               x86Rungs[level][1] + "\"))), or an instruction set that has " + x86Rungs[level][0] + ", as clang asks");
}

auto codegen::Emitter::wideVectorIn(std::string_view text) -> bool
{
  for (size_t at = text.find(" x "); at != std::string_view::npos; at = text.find(" x ", at + 3))
  {
    size_t open = text.rfind('<', at);
    if (open == std::string_view::npos || at - open > 3)
      continue; // (an array's `[32 x i8]`)
    std::string_view count = text.substr(open + 1, at - open - 1), lane = text.substr(at + 3);
    if ((count == "8" && (lane.starts_with("float>") || lane.starts_with("i32>"))) ||
        (count == "4" && (lane.starts_with("double>") || lane.starts_with("i64>"))) ||
        (count == "16" && lane.starts_with("i16>")) || (count == "32" && lane.starts_with("i8>")))
      return true;
  }
  return false;
}

auto codegen::Emitter::avxCall(const std::string& callee, Node* at) -> void
{
  int known = calleeAvx;
  calleeAvx = -1; // (its call's alone)
  if (sh.target.arm64() || !wideVectorIn(callee))
    return;
  if (known < 0)
    fail(at, "a call through a pointer or a virtual function that passes or returns a 256-bit vector by value (an __m256, __m256d or "
             "__m256i): kpp cannot tell whether the function called has AVX, which passes it in one register where SSE passes it "
             "in two; pass it through a pointer");
  bool avx = x86Level(currentTarget) >= 7;
  if (bool(known) != avx)
    fail(at, std::string("a call that passes or returns a 256-bit vector by value (an __m256, __m256d or __m256i) from a function ") +
               (avx ? "with" : "without") + " AVX to one " + (avx ? "without" : "with") + " it, which passes it in " +
               (avx ? "two SSE registers where the caller passes it in one" : "one register where the caller passes it in two SSE ones") +
               ": give both GCC's __attribute__((target(\"avx\"))), or neither, as clang asks");
}

auto codegen::Emitter::sseSetControl(const std::string& bits) -> Value
{
  std::string slot = "%v" + std::to_string(temp++);
  append(allocas, "  ", slot, " = alloca i32\n");
  append(fn, "  store i32 ", bits, ", ptr ", slot, "\n");
  append(fn, "  call void ", sseIntrinsic("llvm.x86.sse.ldmxcsr", "void", "ptr"), "(ptr ", slot, ")\n");
  return Value{"", types.voidType(), false};
}

auto codegen::Emitter::sseTranspose(CallExpr* c) -> Value
{
  if (c->args.size() != 4)
    fail(c, "_MM_TRANSPOSE4_PS with " + std::to_string(c->args.size()) + " arguments: clang's macro takes the four rows");
  const Ty* v4f = types.vectorType(types.floatType(32), 4);
  for (Expr* row : c->args)
    if (const Ty* t = row->ty ? types.stripRef(row->ty) : nullptr; !t || t->isConst || types.unqualified(t) != v4f)
      fail(row, "_MM_TRANSPOSE4_PS of " + (row->ty ? types.toString(row->ty, &symbols) : std::string("an operand without a type")) +
                  ": it writes the columns into its rows, each an __m128 that is not const");
  const std::string ll = llType(v4f, c);
  auto shuffled = [&](const std::string& a, const std::string& b, const char* lanes)
  {
    std::string r = newTemp();
    append(fn, "  ", r, " = shufflevector ", ll, " ", a, ", ", ll, " ", b, ", <4 x i32> <", lanes, ">\n");
    return r;
  };
  // Two rows' low lanes, or their high ones, one of each in turn; the macro's text names the rows anew for each such pair.
  auto pairOf = [&](size_t row, const char* lanes)
  {
    std::string a = sseArg(c->args[row], v4f, c), b = sseArg(c->args[row + 1], v4f, c);
    return shuffled(a, b, lanes);
  };
  const char* low = "i32 0, i32 4, i32 1, i32 5";
  const char* high = "i32 2, i32 6, i32 3, i32 7";
  const std::string low01 = pairOf(0, low), low23 = pairOf(2, low), high01 = pairOf(0, high), high23 = pairOf(2, high);
  auto write = [&](size_t row, const std::string& a, const std::string& b, const char* lanes)
  {
    std::string column = shuffled(a, b, lanes);
    store(Value{column, v4f}, lvalue(c->args[row]), types.stripRef(c->args[row]->ty), c);
  };
  write(0, low01, low23, "i32 0, i32 1, i32 4, i32 5");
  write(1, low01, low23, "i32 2, i32 3, i32 6, i32 7");
  write(2, high01, high23, "i32 0, i32 1, i32 4, i32 5");
  write(3, high01, high23, "i32 2, i32 3, i32 6, i32 7");
  return Value{"", types.voidType(), false};
}

auto codegen::Emitter::sseBuiltin(NameExpr* n, CallExpr* c) -> std::optional<Value>
{
  std::optional<Value> v = sseX86(n, c);
  if (v && sh.target.arm64())
    unsupported(c, "the x86 intrinsic " + sym(n->name.parts[0].symbol) + " for " + sh.target.triple + ", which has no SSE");
  return v;
}

auto codegen::Emitter::sseX86(NameExpr* n, CallExpr* c) -> std::optional<Value>
{
  if (n->name.parts.size() != 1)
    return std::nullopt;
  std::string name = sym(n->name.parts[0].symbol);

  // _MM_SHUFFLE(z, y, x, w) = ((z<<6)|(y<<4)|(x<<2)|w)
  if (name == "_MM_SHUFFLE" && c->args.size() == 4)
  {
    auto e = [&](int i) { return evalConst(c->args[i], 0); };
    auto z = e(0), y = e(1), x = e(2), w = e(3);
    if (z && y && x && w)
      return Value{std::to_string((*z << 6) | (*y << 4) | (*x << 2) | *w), types.intType(32)};
    return std::nullopt;
  }
  if (name == "_MM_SHUFFLE2" && c->args.size() == 2)
  {
    auto a = evalConst(c->args[0], 0), b = evalConst(c->args[1], 0);
    if (a && b)
      return Value{std::to_string((*a << 1) | *b), types.intType(32)};
    return std::nullopt;
  }
  // The control register's parts, function-like macros: `_MM_GET_ROUNDING_MODE()` is `_mm_getcsr() & _MM_ROUND_MASK`,
  // `_MM_SET_ROUNDING_MODE(x)` is `_mm_setcsr((_mm_getcsr() & ~_MM_ROUND_MASK) | (x))`.
  if (uint32_t mask = sseControlMask(name))
  {
    const bool sets = name.starts_with("_MM_SET_");
    if (c->args.size() != (sets ? 1 : 0))
      fail(c, name + " with " + std::to_string(c->args.size()) + " arguments: clang's macro takes " + (sets ? "the bits to set" : "none"));
    const Ty* u32 = types.intType(32, true);
    std::optional<Value> csr = sseMore("_mm_getcsr", c);
    std::string bits = newTemp();
    append(fn, "  ", bits, " = and i32 ", csr->text, ", ", std::to_string(int32_t(sets ? ~mask : mask)), "\n");
    if (!sets)
      return Value{bits, u32};
    std::string all = newTemp(), given = sseScalar(c->args[0], u32, c);
    append(fn, "  ", all, " = or i32 ", bits, ", ", given, "\n");
    return sseSetControl(all);
  }
  if (name == "_MM_TRANSPOSE4_PS")
    return sseTranspose(c);

  if (name.starts_with("_mm256_"))
    return avx(name, c);
  if (name == "_tpause" && c->args.size() == 2)
  {
    // WAITPKG's timed pause until the TSC reaches the deadline (the counter's high and low halves in edx and eax), its
    // control the C0.1 or C0.2 state: the carry flag, set when the OS's limit ended it first.
    sseExtension("waitpkg");
    std::string control = sseScalar(c->args[0], types.intType(32, true), c);
    std::string counter = sseScalar(c->args[1], types.intType(64, true), c);
    std::string high = newTemp(), high32 = newTemp(), low = newTemp();
    append(fn, "  ", high, " = lshr i64 ", counter, ", 32\n");
    append(fn, "  ", high32, " = trunc i64 ", high, " to i32\n");
    append(fn, "  ", low, " = trunc i64 ", counter, " to i32\n");
    std::string i = sseIntrinsic("llvm.x86.tpause", "i8", "i32, i32, i32");
    return Value{sseCall(i, "i8", "i32 " + control + ", i32 " + high32 + ", i32 " + low), types.intType(8, true)};
  }
  if (!name.starts_with("_mm_"))
    return std::nullopt;
  if (std::optional<Value> v = mmx(name, c))
    return v;

  // Determine the vector type from the name suffix.
  const Ty* v4f = types.vectorType(types.floatType(32), 4);
  const Ty* v2d = types.vectorType(types.floatType(64), 2);
  const Ty* v4i = types.vectorType(types.intType(32), 4);
  const Ty* v2i64 = types.vectorType(types.intType(64), 2);
  const Ty* v16i8 = types.vectorType(types.intType(8), 16);

  auto ll = [&](const Ty* t) { return llType(t, c); };

  // --- undefined (zero args) ---
  if (name == "_mm_undefined_ps")  return sseResult("undef", v4f, c);
  if (name == "_mm_undefined_pd")  return sseResult("undef", v2d, c);
  if (name == "_mm_undefined_si128") return sseResult("undef", v4i, c);
  if (name == "_mm_setzero_si128") return sseResult("zeroinitializer", v4i, c);

  // --- arithmetic: binary float ---
  auto floatBinOp = [&](const std::string& op, const Ty* vt) -> std::optional<Value>
  {
    if (c->args.size() < 2) return std::nullopt;
    std::string a = sseArg(c->args[0], vt, c);
    std::string b = sseArg(c->args[1], vt, c);
    return sseResult(sseBinOp(op, ll(vt), a, b), vt, c);
  };

  if (name == "_mm_add_ps")  return floatBinOp("fadd", v4f);
  if (name == "_mm_sub_ps")  return floatBinOp("fsub", v4f);
  if (name == "_mm_mul_ps")  return floatBinOp("fmul", v4f);
  if (name == "_mm_div_ps")  return floatBinOp("fdiv", v4f);
  if (name == "_mm_add_pd")  return floatBinOp("fadd", v2d);
  if (name == "_mm_sub_pd")  return floatBinOp("fsub", v2d);
  if (name == "_mm_mul_pd")  return floatBinOp("fmul", v2d);
  if (name == "_mm_div_pd")  return floatBinOp("fdiv", v2d);

  // --- arithmetic: binary integer ---
  auto intBinOp = [&](const std::string& op, const Ty* vt) -> std::optional<Value>
  {
    if (c->args.size() < 2) return std::nullopt;
    std::string a = sseArg(c->args[0], vt, c);
    std::string b = sseArg(c->args[1], vt, c);
    return sseResult(sseBinOp(op, ll(vt), a, b), vt, c);
  };

  if (name == "_mm_add_epi32") return intBinOp("add", v4i);
  if (name == "_mm_sub_epi32") return intBinOp("sub", v4i);

  // --- bitwise: implemented as integer and/or/xor then bitcast back ---
  auto bitwiseOp = [&](const std::string& op, const Ty* vt) -> std::optional<Value>
  {
    if (c->args.size() < 2) return std::nullopt;
    // Load as the native type, bitcast to i128 for the operation, bitcast back.
    std::string a = sseArg(c->args[0], vt, c);
    std::string b = sseArg(c->args[1], vt, c);
    // For float types, bitcast to <4 x i32> for the integer operation.
    bool needsCast = (vt == v4f || vt == v2d);
    const Ty* intVt = (vt == v2d) ? v2i64 : v4i;
    std::string ai = a, bi = b;
    if (needsCast)
    {
      ai = newTemp(); append(fn, "  ", ai, " = bitcast ", ll(vt), " ", a, " to ", ll(intVt), "\n");
      bi = newTemp(); append(fn, "  ", bi, " = bitcast ", ll(vt), " ", b, " to ", ll(intVt), "\n");
    }
    std::string ri = sseBinOp(op, ll(intVt), ai, bi);
    std::string res = ri;
    if (needsCast)
    {
      res = newTemp(); append(fn, "  ", res, " = bitcast ", ll(intVt), " ", ri, " to ", ll(vt), "\n");
    }
    return sseResult(res, vt, c);
  };

  if (name == "_mm_and_ps")    return bitwiseOp("and", v4f);
  if (name == "_mm_or_ps")     return bitwiseOp("or", v4f);
  if (name == "_mm_xor_ps")    return bitwiseOp("xor", v4f);
  if (name == "_mm_and_pd")    return bitwiseOp("and", v2d);
  if (name == "_mm_or_pd")     return bitwiseOp("or", v2d);
  if (name == "_mm_xor_pd")    return bitwiseOp("xor", v2d);
  if (name == "_mm_and_si128") return bitwiseOp("and", v4i);
  if (name == "_mm_or_si128")  return bitwiseOp("or", v4i);
  if (name == "_mm_xor_si128") return bitwiseOp("xor", v4i);

  // andnot: ~a & b
  auto andnotOp = [&](const Ty* vt) -> std::optional<Value>
  {
    if (c->args.size() < 2) return std::nullopt;
    std::string a = sseArg(c->args[0], vt, c);
    std::string b = sseArg(c->args[1], vt, c);
    bool needsCast = (vt == v4f || vt == v2d);
    const Ty* intVt = (vt == v2d) ? v2i64 : v4i;
    std::string ai = a, bi = b;
    if (needsCast)
    {
      ai = newTemp(); append(fn, "  ", ai, " = bitcast ", ll(vt), " ", a, " to ", ll(intVt), "\n");
      bi = newTemp(); append(fn, "  ", bi, " = bitcast ", ll(vt), " ", b, " to ", ll(intVt), "\n");
    }
    // NOT a
    std::string notA = newTemp();
    append(fn, "  ", notA, " = xor ", ll(intVt), " ", ai, ", <");
    for (uint32_t i = 0; i < intVt->count; ++i) append(fn, (i ? ", " : ""), std::string(intVt->inner->bits == 64 ? "i64 -1" : "i32 -1"));
    fn += ">\n";
    std::string ri = sseBinOp("and", ll(intVt), notA, bi);
    std::string res = ri;
    if (needsCast)
    {
      res = newTemp(); append(fn, "  ", res, " = bitcast ", ll(intVt), " ", ri, " to ", ll(vt), "\n");
    }
    return sseResult(res, vt, c);
  };

  if (name == "_mm_andnot_ps")    return andnotOp(v4f);
  if (name == "_mm_andnot_pd")    return andnotOp(v2d);
  if (name == "_mm_andnot_si128") return andnotOp(v4i);

  // --- float comparisons: fcmp, then select to produce all-ones or all-zeros mask ---
  auto cmpOp = [&](const std::string& pred, const Ty* vt) -> std::optional<Value>
  {
    if (c->args.size() < 2) return std::nullopt;
    std::string a = sseArg(c->args[0], vt, c);
    std::string b = sseArg(c->args[1], vt, c);
    std::string cmp = newTemp();
    std::string boolVt = "<" + std::to_string(vt->count) + " x i1>";
    append(fn, "  ", cmp, " = fcmp ", pred, " ", ll(vt), " ", a, ", ", b, "\n");
    // Select: true → all-ones, false → all-zeros (as float bit pattern)
    const Ty* intVt = (vt == v2d) ? v2i64 : v4i;
    std::string allOnes = "<";
    for (uint32_t i = 0; i < intVt->count; ++i) append(allOnes, (i ? ", " : ""), std::string(intVt->inner->bits == 64 ? "i64 -1" : "i32 -1"));
    allOnes += ">";
    std::string sel = newTemp();
    append(fn, "  ", sel, " = select ", boolVt, " ", cmp, ", ", ll(intVt), " ", allOnes, ", ", ll(intVt), " zeroinitializer\n");
    std::string res = newTemp();
    append(fn, "  ", res, " = bitcast ", ll(intVt), " ", sel, " to ", ll(vt), "\n");
    return sseResult(res, vt, c);
  };

  if (name == "_mm_cmpeq_ps")  return cmpOp("oeq", v4f);
  if (name == "_mm_cmpge_ps")  return cmpOp("oge", v4f);
  if (name == "_mm_cmpgt_ps")  return cmpOp("ogt", v4f);
  if (name == "_mm_cmple_ps")  return cmpOp("ole", v4f);
  if (name == "_mm_cmplt_ps")  return cmpOp("olt", v4f);
  if (name == "_mm_cmpneq_ps") return cmpOp("une", v4f);
  if (name == "_mm_cmpeq_pd")  return cmpOp("oeq", v2d);
  if (name == "_mm_cmpge_pd")  return cmpOp("oge", v2d);
  if (name == "_mm_cmpgt_pd")  return cmpOp("ogt", v2d);
  if (name == "_mm_cmple_pd")  return cmpOp("ole", v2d);
  if (name == "_mm_cmplt_pd")  return cmpOp("olt", v2d);
  if (name == "_mm_cmpneq_pd") return cmpOp("une", v2d);
  if (name == "_mm_cmpord_ps")   return cmpOp("ord", v4f); // (neither lane a NaN)
  if (name == "_mm_cmpunord_ps") return cmpOp("uno", v4f); // (either lane a NaN)
  if (name == "_mm_cmpord_pd")   return cmpOp("ord", v2d);
  if (name == "_mm_cmpunord_pd") return cmpOp("uno", v2d);

  // --- integer comparisons ---
  auto icmpOp = [&](const std::string& pred, const Ty* vt) -> std::optional<Value>
  {
    if (c->args.size() < 2) return std::nullopt;
    std::string a = sseArg(c->args[0], vt, c);
    std::string b = sseArg(c->args[1], vt, c);
    std::string cmp = newTemp();
    std::string boolVt = "<" + std::to_string(vt->count) + " x i1>";
    append(fn, "  ", cmp, " = icmp ", pred, " ", ll(vt), " ", a, ", ", b, "\n");
    std::string sel = newTemp();
    std::string allOnes = "<";
    for (uint32_t i = 0; i < vt->count; ++i) append(allOnes, (i ? ", " : ""), std::string(vt->inner->bits == 64 ? "i64 -1" : "i32 -1"));
    allOnes += ">";
    append(fn, "  ", sel, " = select ", boolVt, " ", cmp, ", ", ll(vt), " ", allOnes, ", ", ll(vt), " zeroinitializer\n");
    return sseResult(sel, vt, c);
  };

  if (name == "_mm_cmpeq_epi32") return icmpOp("eq", v4i);
  if (name == "_mm_cmpgt_epi32") return icmpOp("sgt", v4i);
  if (name == "_mm_cmplt_epi32") return icmpOp("slt", v4i);

  // --- set (splat / build) ---
  if (name == "_mm_set1_ps" && c->args.size() >= 1)
  {
    std::string s = sseScalar(c->args[0], types.floatType(32), c);
    std::string v = newTemp();
    append(fn, "  ", v, " = insertelement ", ll(v4f), " undef, float ", s, ", i32 0\n");
    std::string splat = newTemp();
    append(fn, "  ", splat, " = shufflevector ", ll(v4f), " ", v, ", ", ll(v4f), " undef, <4 x i32> zeroinitializer\n");
    return sseResult(splat, v4f, c);
  }
  if (name == "_mm_set1_pd" && c->args.size() >= 1)
  {
    std::string s = sseScalar(c->args[0], types.floatType(64), c);
    std::string v = newTemp();
    append(fn, "  ", v, " = insertelement ", ll(v2d), " undef, double ", s, ", i32 0\n");
    std::string splat = newTemp();
    append(fn, "  ", splat, " = shufflevector ", ll(v2d), " ", v, ", ", ll(v2d), " undef, <2 x i32> zeroinitializer\n");
    return sseResult(splat, v2d, c);
  }
  if (name == "_mm_set1_epi32" && c->args.size() >= 1)
  {
    std::string s = sseScalar(c->args[0], types.intType(32), c);
    std::string v = newTemp();
    append(fn, "  ", v, " = insertelement ", ll(v4i), " undef, i32 ", s, ", i32 0\n");
    std::string splat = newTemp();
    append(fn, "  ", splat, " = shufflevector ", ll(v4i), " ", v, ", ", ll(v4i), " undef, <4 x i32> zeroinitializer\n");
    return sseResult(splat, v4i, c);
  }
  // _mm_set_ps(d, c, b, a) builds <a, b, c, d> — note reversed order
  if (name == "_mm_set_ps" && c->args.size() >= 4)
  {
    std::string vec = "undef";
    for (int i = 3; i >= 0; --i)
    {
      std::string s = sseScalar(c->args[i], types.floatType(32), c);
      std::string next = newTemp();
      append(fn, "  ", next, " = insertelement ", ll(v4f), " ", vec, ", float ", s, ", i32 ", decimal(3 - i), "\n");
      vec = next;
    }
    return sseResult(vec, v4f, c);
  }
  if (name == "_mm_set_pd" && c->args.size() >= 2)
  {
    std::string s0 = sseScalar(c->args[1], types.floatType(64), c);
    std::string s1 = sseScalar(c->args[0], types.floatType(64), c);
    std::string v = newTemp();
    append(fn, "  ", v, " = insertelement ", ll(v2d), " undef, double ", s0, ", i32 0\n");
    std::string v2 = newTemp();
    append(fn, "  ", v2, " = insertelement ", ll(v2d), " ", v, ", double ", s1, ", i32 1\n");
    return sseResult(v2, v2d, c);
  }
  if (name == "_mm_set_epi32" && c->args.size() >= 4)
  {
    std::string vec = "undef";
    for (int i = 3; i >= 0; --i)
    {
      std::string s = sseScalar(c->args[i], types.intType(32), c);
      std::string next = newTemp();
      append(fn, "  ", next, " = insertelement ", ll(v4i), " ", vec, ", i32 ", s, ", i32 ", decimal(3 - i), "\n");
      vec = next;
    }
    return sseResult(vec, v4i, c);
  }

  // --- load (unaligned) ---
  if (name == "_mm_loadu_ps" && c->args.size() >= 1)
  {
    std::string p = rvalue(c->args[0]).text;
    std::string r = newTemp();
    append(fn, "  ", r, " = load ", ll(v4f), ", ptr ", p, ", align 1\n");
    return sseResult(r, v4f, c);
  }
  if (name == "_mm_loadu_pd" && c->args.size() >= 1)
  {
    std::string p = rvalue(c->args[0]).text;
    std::string r = newTemp();
    append(fn, "  ", r, " = load ", ll(v2d), ", ptr ", p, ", align 1\n");
    return sseResult(r, v2d, c);
  }
  if (name == "_mm_loadu_si128" && c->args.size() >= 1)
  {
    std::string p = rvalue(c->args[0]).text;
    std::string r = newTemp();
    append(fn, "  ", r, " = load ", ll(v4i), ", ptr ", p, ", align 1\n");
    return sseResult(r, v4i, c);
  }

  // --- store (unaligned) — returns void ---
  if (name == "_mm_storeu_ps" && c->args.size() >= 2)
  {
    std::string p = rvalue(c->args[0]).text;
    std::string v = sseArg(c->args[1], v4f, c);
    append(fn, "  store ", ll(v4f), " ", v, ", ptr ", p, ", align 1\n");
    return Value{"", types.voidType(), false};
  }
  if (name == "_mm_storeu_pd" && c->args.size() >= 2)
  {
    std::string p = rvalue(c->args[0]).text;
    std::string v = sseArg(c->args[1], v2d, c);
    append(fn, "  store ", ll(v2d), " ", v, ", ptr ", p, ", align 1\n");
    return Value{"", types.voidType(), false};
  }

  // --- cast (bitcast between vector types, no conversion) ---
  auto castOp = [&](const Ty* from, const Ty* to) -> std::optional<Value>
  {
    if (c->args.size() < 1) return std::nullopt;
    std::string a = sseArg(c->args[0], from, c);
    std::string r = newTemp();
    append(fn, "  ", r, " = bitcast ", ll(from), " ", a, " to ", ll(to), "\n");
    return sseResult(r, to, c);
  };

  if (name == "_mm_castps_si128") return castOp(v4f, v4i);
  if (name == "_mm_castsi128_ps") return castOp(v4i, v4f);
  if (name == "_mm_castps_pd")    return castOp(v4f, v2d);
  if (name == "_mm_castpd_ps")    return castOp(v2d, v4f);
  if (name == "_mm_castsi128_pd") return castOp(v4i, v2d);
  if (name == "_mm_castpd_si128") return castOp(v2d, v4i);

  // --- convert (type conversion) ---
  if (name == "_mm_cvtepi32_ps" && c->args.size() >= 1)
  {
    std::string a = sseArg(c->args[0], v4i, c);
    std::string r = newTemp();
    append(fn, "  ", r, " = sitofp ", ll(v4i), " ", a, " to ", ll(v4f), "\n");
    return sseResult(r, v4f, c);
  }
  if (name == "_mm_cvtps_epi32" && c->args.size() >= 1)
  {
    std::string a = sseArg(c->args[0], v4f, c);
    std::string intr = sseIntrinsic("llvm.x86.sse2.cvtps2dq", ll(v4i), ll(v4f));
    return sseResult(sseCall(intr, ll(v4i), ll(v4f) + " " + a), v4i, c);
  }
  if (name == "_mm_cvtps_pd" && c->args.size() >= 1)
  {
    // Low 2 floats → 2 doubles
    std::string a = sseArg(c->args[0], v4f, c);
    const Ty* v2f = types.vectorType(types.floatType(32), 2);
    std::string lo = newTemp();
    append(fn, "  ", lo, " = shufflevector ", ll(v4f), " ", a, ", ", ll(v4f), " undef, <2 x i32> <i32 0, i32 1>\n");
    std::string r = newTemp();
    append(fn, "  ", r, " = fpext ", ll(v2f), " ", lo, " to ", ll(v2d), "\n");
    return sseResult(r, v2d, c);
  }
  if (name == "_mm_cvtpd_ps" && c->args.size() >= 1)
  {
    std::string a = sseArg(c->args[0], v2d, c);
    const Ty* v2f = types.vectorType(types.floatType(32), 2);
    std::string lo = newTemp();
    append(fn, "  ", lo, " = fptrunc ", ll(v2d), " ", a, " to ", ll(v2f), "\n");
    std::string r = newTemp();
    append(fn, "  ", r, " = shufflevector ", ll(v2f), " ", lo, ", ", ll(v2f), " zeroinitializer, <4 x i32> <i32 0, i32 1, i32 2, i32 3>\n");
    return sseResult(r, v4f, c);
  }

  // --- min / max / sqrt / rcp / rsqrt ---
  auto unaryIntr = [&](const std::string& intr, const Ty* vt) -> std::optional<Value>
  {
    if (c->args.size() < 1) return std::nullopt;
    std::string a = sseArg(c->args[0], vt, c);
    std::string i = sseIntrinsic(intr, ll(vt), ll(vt));
    return sseResult(sseCall(i, ll(vt), ll(vt) + " " + a), vt, c);
  };
  auto binaryIntr = [&](const std::string& intr, const Ty* vt) -> std::optional<Value>
  {
    if (c->args.size() < 2) return std::nullopt;
    std::string a = sseArg(c->args[0], vt, c);
    std::string b = sseArg(c->args[1], vt, c);
    std::string i = sseIntrinsic(intr, ll(vt), ll(vt) + ", " + ll(vt));
    return sseResult(sseCall(i, ll(vt), ll(vt) + " " + a + ", " + ll(vt) + " " + b), vt, c);
  };

  if (name == "_mm_min_ps")  return binaryIntr("llvm.x86.sse.min.ps", v4f);
  if (name == "_mm_max_ps")  return binaryIntr("llvm.x86.sse.max.ps", v4f);
  if (name == "_mm_min_pd")  return binaryIntr("llvm.x86.sse2.min.pd", v2d);
  if (name == "_mm_max_pd")  return binaryIntr("llvm.x86.sse2.max.pd", v2d);
  if (name == "_mm_sqrt_ps") return unaryIntr("llvm.sqrt.v4f32", v4f);
  if (name == "_mm_sqrt_pd") return unaryIntr("llvm.sqrt.v2f64", v2d);
  if (name == "_mm_rcp_ps")  return unaryIntr("llvm.x86.sse.rcp.ps", v4f);
  if (name == "_mm_rsqrt_ps") return unaryIntr("llvm.x86.sse.rsqrt.ps", v4f);

  // --- movemask (returns i32) ---
  if (name == "_mm_movemask_ps" && c->args.size() >= 1)
  {
    std::string a = sseArg(c->args[0], v4f, c);
    std::string i = sseIntrinsic("llvm.x86.sse.movmsk.ps", "i32", ll(v4f));
    return Value{sseCall(i, "i32", ll(v4f) + " " + a), types.intType(32)};
  }
  if (name == "_mm_movemask_pd" && c->args.size() >= 1)
  {
    std::string a = sseArg(c->args[0], v2d, c);
    std::string i = sseIntrinsic("llvm.x86.sse2.movmsk.pd", "i32", ll(v2d));
    return Value{sseCall(i, "i32", ll(v2d) + " " + a), types.intType(32)};
  }
  if (name == "_mm_movemask_epi8" && c->args.size() >= 1)
  {
    std::string a = sseArg(c->args[0], v4i, c);
    std::string ab = newTemp();
    append(fn, "  ", ab, " = bitcast ", ll(v4i), " ", a, " to ", ll(v16i8), "\n");
    std::string i = sseIntrinsic("llvm.x86.sse2.pmovmskb.128", "i32", ll(v16i8));
    return Value{sseCall(i, "i32", ll(v16i8) + " " + ab), types.intType(32)};
  }

  // --- shuffle ---
  if (name == "_mm_shuffle_ps" && c->args.size() >= 3)
  {
    std::string a = sseArg(c->args[0], v4f, c);
    std::string b = sseArg(c->args[1], v4f, c);
    auto imm = sseImmediate(c->args[2]);
    if (!imm) return std::nullopt;
    int m = int(*imm);
    int i0 = m & 3, i1 = (m >> 2) & 3, i2 = ((m >> 4) & 3) + 4, i3 = ((m >> 6) & 3) + 4;
    std::string r = newTemp();
    append(fn, "  ", r, " = shufflevector ", ll(v4f), " ", a, ", ", ll(v4f), " ", b,
          ", <4 x i32> <i32 ", decimal(i0), ", i32 ", decimal(i1), ", i32 ", decimal(i2), ", i32 ", decimal(i3), ">\n");
    return sseResult(r, v4f, c);
  }
  if (name == "_mm_shuffle_pd" && c->args.size() >= 3)
  {
    std::string a = sseArg(c->args[0], v2d, c);
    std::string b = sseArg(c->args[1], v2d, c);
    auto imm = sseImmediate(c->args[2]);
    if (!imm) return std::nullopt;
    int m = int(*imm);
    int i0 = m & 1, i1 = ((m >> 1) & 1) + 2;
    std::string r = newTemp();
    append(fn, "  ", r, " = shufflevector ", ll(v2d), " ", a, ", ", ll(v2d), " ", b,
          ", <2 x i32> <i32 ", decimal(i0), ", i32 ", decimal(i1), ">\n");
    return sseResult(r, v2d, c);
  }
  if (name == "_mm_shuffle_epi32" && c->args.size() >= 2)
  {
    std::string a = sseArg(c->args[0], v4i, c);
    auto imm = sseImmediate(c->args[1]);
    if (!imm) return std::nullopt;
    int m = int(*imm);
    int i0 = m & 3, i1 = (m >> 2) & 3, i2 = (m >> 4) & 3, i3 = (m >> 6) & 3;
    std::string r = newTemp();
    append(fn, "  ", r, " = shufflevector ", ll(v4i), " ", a, ", ", ll(v4i), " undef, <4 x i32> <i32 ",
          decimal(i0), ", i32 ", decimal(i1), ", i32 ", decimal(i2), ", i32 ", decimal(i3), ">\n");
    return sseResult(r, v4i, c);
  }

  // --- unpack (interleave) ---
  auto unpackOp = [&](const Ty* vt, bool high) -> std::optional<Value>
  {
    if (c->args.size() < 2) return std::nullopt;
    std::string a = sseArg(c->args[0], vt, c);
    std::string b = sseArg(c->args[1], vt, c);
    uint32_t half = vt->count / 2;
    uint32_t start = high ? half : 0;
    std::string mask = "<" + std::to_string(vt->count) + " x i32> <";
    for (uint32_t i = 0; i < half; ++i)
    {
      if (i) mask += ", ";
      append(mask, "i32 ", decimal(start + i), ", i32 ", decimal(vt->count + start + i));
    }
    mask += ">";
    std::string r = newTemp();
    append(fn, "  ", r, " = shufflevector ", ll(vt), " ", a, ", ", ll(vt), " ", b, ", ", mask, "\n");
    return sseResult(r, vt, c);
  };

  if (name == "_mm_unpacklo_ps")    return unpackOp(v4f, false);
  if (name == "_mm_unpackhi_ps")    return unpackOp(v4f, true);
  if (name == "_mm_unpacklo_pd")    return unpackOp(v2d, false);
  if (name == "_mm_unpackhi_pd")    return unpackOp(v2d, true);
  if (name == "_mm_unpacklo_epi32") return unpackOp(v4i, false);
  if (name == "_mm_unpackhi_epi32") return unpackOp(v4i, true);
  if (name == "_mm_unpacklo_epi64") return unpackOp(v2i64, false);
  if (name == "_mm_unpackhi_epi64") return unpackOp(v2i64, true);

  // --- shifts ---
  // Immediate shifts: slli, srli, srai
  // (The hardware's: a count past the width gives 0, or the sign. An IR shift of one is poison,
  // which an optimized build turned into anything.)
  auto shiftImmOp = [&](const std::string& intr, const Ty* vt) -> std::optional<Value>
  {
    if (c->args.size() < 2) return std::nullopt;
    std::string a = sseArg(c->args[0], vt, c);
    std::string imm = sseScalar(c->args[1], types.intType(32), c);
    std::string i = sseIntrinsic(intr, ll(vt), ll(vt) + ", i32");
    return sseResult(sseCall(i, ll(vt), ll(vt) + " " + a + ", i32 " + imm), vt, c);
  };

  if (name == "_mm_slli_epi32") return shiftImmOp("llvm.x86.sse2.pslli.d", v4i);
  if (name == "_mm_srli_epi32") return shiftImmOp("llvm.x86.sse2.psrli.d", v4i);
  if (name == "_mm_srai_epi32") return shiftImmOp("llvm.x86.sse2.psrai.d", v4i);

  // Variable shifts (by __m128i count, low 64 bits):
  auto shiftVarOp = [&](const std::string& intr, const Ty* vt) -> std::optional<Value>
  {
    if (c->args.size() < 2) return std::nullopt;
    std::string a = sseArg(c->args[0], vt, c);
    std::string b = sseArg(c->args[1], v4i, c);
    std::string i = sseIntrinsic(intr, ll(vt), ll(vt) + ", " + ll(v4i));
    return sseResult(sseCall(i, ll(vt), ll(vt) + " " + a + ", " + ll(v4i) + " " + b), vt, c);
  };

  if (name == "_mm_sll_epi32") return shiftVarOp("llvm.x86.sse2.psll.d", v4i);
  if (name == "_mm_srl_epi32") return shiftVarOp("llvm.x86.sse2.psrl.d", v4i);
  if (name == "_mm_sra_epi32") return shiftVarOp("llvm.x86.sse2.psra.d", v4i);

  // _mm_srli_si128: byte shift right (psrldq); _mm_bsrli_si128 is its other name
  if ((name == "_mm_srli_si128" || name == "_mm_bsrli_si128") && c->args.size() >= 2)
  {
    std::string a = sseArg(c->args[0], v16i8, c);
    auto imm = sseImmediate(c->args[1]);
    if (!imm) return std::nullopt;
    int shift = int(*imm & 0xFF); // (the instruction's byte; from 16 on all zero, as clang's)
    // Build shuffle mask: shift bytes right, fill with zeros
    std::string mask = "<16 x i32> <";
    for (int i = 0; i < 16; ++i)
    {
      if (i) mask += ", ";
      int src = i + shift;
      append(mask, "i32 ", decimal(src < 16 ? src : 16)); // 16+ maps to the zero vector
    }
    mask += ">";
    std::string r = newTemp();
    append(fn, "  ", r, " = shufflevector ", ll(v16i8), " ", a, ", ", ll(v16i8), " zeroinitializer, ", mask, "\n");
    // Bitcast back to v4i
    std::string res = newTemp();
    append(fn, "  ", res, " = bitcast ", ll(v16i8), " ", r, " to ", ll(v4i), "\n");
    return sseResult(res, v4i, c);
  }

  // --- widening multiply ---
  if (name == "_mm_mul_epu32" && c->args.size() >= 2)
  {
    std::string a = sseArg(c->args[0], v4i, c);
    std::string b = sseArg(c->args[1], v4i, c);
    std::string i = sseIntrinsic("llvm.x86.sse2.pmulu.dq", ll(v2i64), ll(v4i) + ", " + ll(v4i));
    return sseResult(sseCall(i, ll(v2i64), ll(v4i) + " " + a + ", " + ll(v4i) + " " + b), v2i64, c);
  }

  return sseMore(name, c);
}

auto codegen::Emitter::sseMore(const std::string& name, CallExpr* c) -> std::optional<Value>
{
  const Ty* v4f = types.vectorType(types.floatType(32), 4);
  const Ty* v2d = types.vectorType(types.floatType(64), 2);
  const Ty* v4i = types.vectorType(types.intType(32), 4);
  const Ty* v2i64 = types.vectorType(types.intType(64), 2);
  const Ty* v8i16 = types.vectorType(types.intType(16), 8);
  const Ty* v16i8 = types.vectorType(types.intType(8), 16);
  const Ty* f32 = types.floatType(32);
  const Ty* f64 = types.floatType(64);
  auto ll = [&](const Ty* t) { return llType(t, c); };
  auto need = [&](size_t n)
  {
    if (c->args.size() < n)
      unsupported(c, name + " with " + std::to_string(c->args.size()) + " arguments");
  };
  auto arg = [&](size_t i, const Ty* vt) { return sseArg(c->args[i], vt, c); };
  auto asInt = [&](const std::string& r, const Ty* lanes) -> Value
  {
    if (lanes == v4i)
      return sseResult(r, v4i, c);
    std::string b = newTemp();
    append(fn, "  ", b, " = bitcast ", ll(lanes), " ", r, " to ", ll(v4i), "\n");
    return sseResult(b, v4i, c);
  };
  auto vecName = [&](const Ty* vt) { return "v" + std::to_string(vt->count) + (vt->inner->kind == TyKind::Float ? "f" : "i") + std::to_string(vt->inner->bits); };
  auto call2 = [&](const std::string& intrinsic, const Ty* ret, const Ty* in, const std::string& a, const std::string& b)
  {
    std::string i = sseIntrinsic(intrinsic, ll(ret), ll(in) + ", " + ll(in));
    return sseCall(i, ll(ret), ll(in) + " " + a + ", " + ll(in) + " " + b);
  };
  auto constArg = [&](size_t i) -> int64_t
  {
    std::optional<int64_t> v = sseImmediate(c->args[i]);
    if (!v)
      unsupported(c, name + " with an operand that is no constant");
    return *v;
  };
  auto laneScalar = [&](const Ty* vt) { return vt->inner; };
  auto build = [&](const Ty* vt, const std::vector<size_t>& order) // lane i from argument order[i]
  {
    std::string vec = "undef";
    for (size_t i = 0; i < order.size(); ++i)
    {
      std::string s = sseScalar(c->args[order[i]], laneScalar(vt), c);
      std::string next = newTemp();
      fn += "  " + next + " = insertelement " + ll(vt) + " " + vec + ", " + ll(laneScalar(vt)) + " " + s + ", i32 " + std::to_string(i) + "\n";
      vec = next;
    }
    return vec;
  };
  auto splat = [&](const Ty* vt)
  {
    std::string s = sseScalar(c->args[0], laneScalar(vt), c);
    std::string one = newTemp(), all = newTemp();
    append(fn, "  ", one, " = insertelement ", ll(vt), " undef, ", ll(laneScalar(vt)), " ", s, ", i32 0\n");
    append(fn, "  ", all, " = shufflevector ", ll(vt), " ", one, ", ", ll(vt), " undef, <", decimal(vt->count), " x i32> zeroinitializer\n");
    return all;
  };
  auto lowLane = [&](const Ty* vt, const std::string& scalar) // `scalar` in lane 0, the other lanes zero
  {
    std::string r = newTemp();
    append(fn, "  ", r, " = insertelement ", ll(vt), " zeroinitializer, ", ll(laneScalar(vt)), " ", scalar, ", i32 0\n");
    return r;
  };
  auto extract = [&](const Ty* vt, const std::string& v, int lane)
  {
    std::string r = newTemp();
    append(fn, "  ", r, " = extractelement ", ll(vt), " ", v, ", i32 ", decimal(lane), "\n");
    return r;
  };
  std::string suffix = name.substr(name.rfind('_') + 1);
  const Ty* lanes = suffix == "epi8" || suffix == "epu8" ? v16i8 : suffix == "epi16" || suffix == "epu16" ? v8i16
                  : suffix == "epi32" || suffix == "epu32" ? v4i : suffix == "epi64" || suffix == "epi64x" ? v2i64 : nullptr;
  bool unsignedLanes = suffix.size() > 2 && suffix[2] == 'u';

  // --- lane arithmetic (epi32 add/sub are sseBuiltin's) ---
  if ((name.starts_with("_mm_add_ep") || name.starts_with("_mm_sub_ep") || name == "_mm_mullo_epi16" || name == "_mm_mullo_epi32") && lanes)
  {
    need(2);
    std::string op = name.starts_with("_mm_add") ? "add" : name.starts_with("_mm_sub") ? "sub" : "mul";
    return asInt(sseBinOp(op, ll(lanes), arg(0, lanes), arg(1, lanes)), lanes);
  }
  if ((name.starts_with("_mm_adds_ep") || name.starts_with("_mm_subs_ep")) && lanes)
  {
    need(2);
    std::string op = std::string(unsignedLanes ? "u" : "s") + (name.starts_with("_mm_adds") ? "add" : "sub") + ".sat";
    return asInt(call2("llvm." + op + "." + vecName(lanes), lanes, lanes, arg(0, lanes), arg(1, lanes)), lanes);
  }
  if ((name.starts_with("_mm_min_ep") || name.starts_with("_mm_max_ep")) && lanes)
  {
    need(2);
    std::string op = std::string(unsignedLanes ? "u" : "s") + (name.starts_with("_mm_min") ? "min" : "max");
    return asInt(call2("llvm." + op + "." + vecName(lanes), lanes, lanes, arg(0, lanes), arg(1, lanes)), lanes);
  }
  if (name == "_mm_mulhi_epi16" || name == "_mm_mulhi_epu16")
  {
    need(2);
    return asInt(call2(name == "_mm_mulhi_epi16" ? "llvm.x86.sse2.pmulh.w" : "llvm.x86.sse2.pmulhu.w", v8i16, v8i16, arg(0, v8i16), arg(1, v8i16)), v8i16);
  }
  if (name == "_mm_madd_epi16")
  {
    need(2);
    return asInt(call2("llvm.x86.sse2.pmadd.wd", v4i, v8i16, arg(0, v8i16), arg(1, v8i16)), v4i);
  }
  if (name == "_mm_sad_epu8")
  {
    need(2);
    return asInt(call2("llvm.x86.sse2.psad.bw", v2i64, v16i8, arg(0, v16i8), arg(1, v16i8)), v2i64);
  }
  if (name == "_mm_avg_epu8" || name == "_mm_avg_epu16")
  {
    // The unsigned lanes' averages rounded up, (a + b + 1) >> 1 without an overflow
    need(2);
    std::string a = arg(0, lanes), b = arg(1, lanes);
    return asInt(call2(lanes == v16i8 ? "llvm.x86.sse2.pavg.b" : "llvm.x86.sse2.pavg.w", lanes, lanes, a, b), lanes);
  }
  if (name == "_mm_mul_epi32")
  {
    // SSE4.1's signed products of the even lanes, 64 bits each: those lanes widened by sign, then multiplied
    need(2);
    std::string wide[2] = {arg(0, v2i64), arg(1, v2i64)};
    for (std::string& v : wide)
      v = sseBinOp("ashr", ll(v2i64), sseBinOp("shl", ll(v2i64), v, "<i64 32, i64 32>"), "<i64 32, i64 32>");
    return asInt(sseBinOp("mul", ll(v2i64), wide[0], wide[1]), v2i64);
  }

  // --- packs ---
  if (name == "_mm_packs_epi32")
  {
    need(2);
    return asInt(call2("llvm.x86.sse2.packssdw.128", v8i16, v4i, arg(0, v4i), arg(1, v4i)), v8i16);
  }
  if (name == "_mm_packs_epi16" || name == "_mm_packus_epi16")
  {
    need(2);
    return asInt(call2(name == "_mm_packs_epi16" ? "llvm.x86.sse2.packsswb.128" : "llvm.x86.sse2.packuswb.128", v16i8, v8i16, arg(0, v8i16), arg(1, v8i16)), v16i8);
  }
  if (name == "_mm_packus_epi32")
  {
    need(2);
    sseExtension("sse4.1");
    return asInt(call2("llvm.x86.sse41.packusdw", v8i16, v4i, arg(0, v4i), arg(1, v4i)), v8i16);
  }

  // --- SSE3's sums and differences of neighbouring lanes, the first operand's pairs then the second's, and its
  //     difference in the even lanes beside the sum in the odd ones (addsub); SSSE3's sums and differences of
  //     neighbouring integer lanes (hadds and hsubs saturate), a's lanes negated, kept or 0 by the sign of b's (sign),
  //     the rounded high halves of products (mulhrs), and its products of unsigned and signed bytes, pairs summed with
  //     saturation: their instructions' ---
  if (name == "_mm_hadd_ps" || name == "_mm_hsub_ps" || name == "_mm_hadd_pd" || name == "_mm_hsub_pd" ||
      name == "_mm_addsub_ps" || name == "_mm_addsub_pd")
  {
    need(2);
    sseExtension("sse3");
    const Ty* vt = suffix == "ps" ? v4f : v2d;
    std::string a = arg(0, vt), b = arg(1, vt);
    return sseResult(call2("llvm.x86.sse3." + name.substr(4, name.size() - 7) + "." + suffix, vt, vt, a, b), vt, c);
  }
  if (name == "_mm_hadd_epi16" || name == "_mm_hadd_epi32" || name == "_mm_hadds_epi16" || name == "_mm_hsub_epi16" ||
      name == "_mm_hsub_epi32" || name == "_mm_hsubs_epi16" || name == "_mm_sign_epi8" || name == "_mm_sign_epi16" ||
      name == "_mm_sign_epi32" || name == "_mm_mulhrs_epi16")
  {
    need(2);
    sseExtension("ssse3");
    std::string operation = name.substr(4, name.rfind('_') - 4), lane = lanes == v16i8 ? "b" : lanes == v8i16 ? "w" : "d";
    std::string intrinsic = operation == "mulhrs" ? "pmul.hr.sw"
                          : operation == "sign"   ? "psign." + lane
                                                  : "ph" + operation.substr(1, 3) + (operation.back() == 's' ? ".s" : ".") + lane;
    std::string a = arg(0, lanes), b = arg(1, lanes);
    return asInt(call2("llvm.x86.ssse3." + intrinsic + ".128", lanes, lanes, a, b), lanes); // ("phadd.sw", _mm_hadds_epi16's)
  }
  if (name == "_mm_maddubs_epi16")
  {
    need(2);
    sseExtension("ssse3");
    std::string a = arg(0, v16i8), b = arg(1, v16i8);
    return asInt(call2("llvm.x86.ssse3.pmadd.ub.sw.128", v8i16, v16i8, a, b), v8i16);
  }

  // --- lane compares: all ones where true (epi32 ones are sseBuiltin's) ---
  if ((name.starts_with("_mm_cmpeq_ep") || name.starts_with("_mm_cmpgt_ep") || name.starts_with("_mm_cmplt_ep")) && lanes && lanes != v4i)
  {
    need(2);
    std::string pred = name.starts_with("_mm_cmpeq") ? "eq" : name.starts_with("_mm_cmpgt") ? "sgt" : "slt";
    std::string cmp = newTemp(), r = newTemp();
    append(fn, "  ", cmp, " = icmp ", pred, " ", ll(lanes), " ", arg(0, lanes), ", ", arg(1, lanes), "\n");
    append(fn, "  ", r, " = sext <", decimal(lanes->count), " x i1> ", cmp, " to ", ll(lanes), "\n");
    return asInt(r, lanes);
  }

  // --- shifts of 16- and 64-bit lanes by a count (the hardware's: a count past the width gives 0, or the sign) ---
  if ((name == "_mm_slli_epi16" || name == "_mm_srli_epi16" || name == "_mm_srai_epi16" || name == "_mm_slli_epi64" || name == "_mm_srli_epi64"))
  {
    need(2);
    std::string kind = name.substr(4, 4) == "slli" ? "pslli" : name.substr(4, 4) == "srli" ? "psrli" : "psrai";
    std::string intrinsic = "llvm.x86.sse2." + kind + (lanes == v8i16 ? ".w" : ".q");
    std::string i = sseIntrinsic(intrinsic, ll(lanes), ll(lanes) + ", i32");
    return asInt(sseCall(i, ll(lanes), ll(lanes) + " " + arg(0, lanes) + ", i32 " + sseScalar(c->args[1], types.intType(32), c)), lanes);
  }
  if (name == "_mm_sll_epi16" || name == "_mm_srl_epi16" || name == "_mm_sra_epi16" || name == "_mm_sll_epi64" || name == "_mm_srl_epi64")
  {
    // (by the low 64 bits of the second operand; the 32-bit lanes' are sseBuiltin's)
    need(2);
    std::string a = arg(0, lanes), b = arg(1, lanes);
    return asInt(call2("llvm.x86.sse2.p" + name.substr(4, 3) + (lanes == v8i16 ? ".w" : ".q"), lanes, lanes, a, b), lanes);
  }
  if (name == "_mm_slli_si128" || name == "_mm_bslli_si128")
  {
    need(2);
    int64_t shift = constArg(1) & 0xFF; // (the instruction's byte; from 16 on all zero, as clang's)
    std::string mask = "<16 x i32> <";
    for (int i = 0; i < 16; ++i)
      append(mask, (i ? ", i32 " : "i32 "), decimal(i - shift >= 0 && shift <= 15 ? 16 + (i - shift) : 0)); // zero vector first, then the bytes moved up
    mask += ">";
    std::string r = newTemp();
    append(fn, "  ", r, " = shufflevector ", ll(v16i8), " zeroinitializer, ", ll(v16i8), " ", arg(0, v16i8), ", ", mask, "\n");
    return asInt(r, v16i8);
  }

  if (name == "_mm_alignr_epi8")
  {
    // SSSE3's: the 32 bytes of the first operand above the second's moved down by the immediate, the lowest 16 of them
    // (past 16 the first's alone with zeros above them, from 32 on zero)
    need(3);
    std::string a = arg(0, v16i8), b = arg(1, v16i8), r = newTemp();
    int64_t bytes = constArg(2) & 0xFF;
    bool both = bytes <= 16;
    int64_t from = both ? bytes : std::min<int64_t>(bytes - 16, 16);
    std::string mask = "<16 x i32> <";
    for (int i = 0; i < 16; ++i)
      append(mask, (i ? ", i32 " : "i32 "), decimal(from + i));
    append(fn, "  ", r, " = shufflevector ", ll(v16i8), " ", both ? b : a, ", ", ll(v16i8), " ", both ? a : "zeroinitializer", ", ", mask, ">\n");
    return asInt(r, v16i8);
  }

  // --- shuffles and unpacks on 8- and 16-bit lanes ---
  if (name == "_mm_shufflelo_epi16" || name == "_mm_shufflehi_epi16")
  {
    need(2);
    int64_t imm = constArg(1);
    bool high = name == "_mm_shufflehi_epi16";
    std::string mask = "<8 x i32> <";
    for (int i = 0; i < 8; ++i)
    {
      int lane = i;
      if (high == (i >= 4))
        lane = (high ? 4 : 0) + int((imm >> (2 * (i % 4))) & 3);
      append(mask, (i ? ", i32 " : "i32 "), decimal(lane));
    }
    mask += ">";
    std::string r = newTemp();
    append(fn, "  ", r, " = shufflevector ", ll(v8i16), " ", arg(0, v8i16), ", ", ll(v8i16), " undef, ", mask, "\n");
    return asInt(r, v8i16);
  }
  if ((name.starts_with("_mm_unpacklo_ep") || name.starts_with("_mm_unpackhi_ep")) && (lanes == v16i8 || lanes == v8i16))
  {
    need(2);
    bool high = name.starts_with("_mm_unpackhi");
    uint32_t n = lanes->count, start = high ? n / 2 : 0;
    std::string mask = "<" + std::to_string(n) + " x i32> <";
    for (uint32_t i = 0; i < n / 2; ++i)
      append(mask, (i ? ", i32 " : "i32 "), decimal(start + i), ", i32 ", decimal(n + start + i));
    mask += ">";
    std::string r = newTemp();
    append(fn, "  ", r, " = shufflevector ", ll(lanes), " ", arg(0, lanes), ", ", ll(lanes), " ", arg(1, lanes), ", ", mask, "\n");
    return asInt(r, lanes);
  }
  if (name == "_mm_insert_epi16")
  {
    need(3);
    std::string r = newTemp();
    append(fn, "  ", r, " = insertelement ", ll(v8i16), " ", arg(0, v8i16), ", i16 ", sseScalar(c->args[1], types.intType(16), c), ", i32 ",
          decimal(constArg(2) & 7), "\n");
    return asInt(r, v8i16);
  }
  if (name == "_mm_extract_epi16")
  {
    need(2);
    std::string lane = extract(v8i16, arg(0, v8i16), int(constArg(1) & 7)), r = newTemp();
    append(fn, "  ", r, " = zext i16 ", lane, " to i32\n");
    return Value{r, types.intType(32)};
  }

  // --- conversions ---
  if (name == "_mm_cvtsi128_si32")
  {
    need(1);
    return Value{extract(v4i, arg(0, v4i), 0), types.intType(32)};
  }
  if (name == "_mm_cvtsi128_si64" || name == "_mm_cvtsi128_si64x")
  {
    need(1);
    return Value{extract(v2i64, arg(0, v2i64), 0), types.intType(64)};
  }
  if (name == "_mm_cvtsi32_si128")
  {
    need(1);
    return asInt(lowLane(v4i, sseScalar(c->args[0], types.intType(32), c)), v4i);
  }
  if (name == "_mm_cvtsi64_si128" || name == "_mm_cvtsi64x_si128")
  {
    need(1);
    return asInt(lowLane(v2i64, sseScalar(c->args[0], types.intType(64), c)), v2i64);
  }
  if (name == "_mm_cvtss_f32")
  {
    need(1);
    return Value{extract(v4f, arg(0, v4f), 0), f32};
  }
  if (name == "_mm_cvtsd_f64")
  {
    need(1);
    return Value{extract(v2d, arg(0, v2d), 0), f64};
  }
  if (name == "_mm_cvtss_si32" || name == "_mm_cvt_ss2si" || name == "_mm_cvttss_si32" || name == "_mm_cvtt_ss2si" || name == "_mm_cvtss_si64" ||
      name == "_mm_cvttss_si64" || name == "_mm_cvtsd_si32" || name == "_mm_cvttsd_si32" || name == "_mm_cvtsd_si64" || name == "_mm_cvtsd_si64x" ||
      name == "_mm_cvttsd_si64" || name == "_mm_cvttsd_si64x")
  {
    // The lowest lane to an integer: rounded by the current rounding mode (to nearest even by
    // default), or truncated (cvtt); out of range the integer indefinite (INT_MIN), as the
    // instruction gives, never an fptosi's poison.
    need(1);
    bool single = name.find("ss") != std::string::npos, truncate = name.starts_with("_mm_cvtt"), wide = name.find("si64") != std::string::npos;
    const Ty* in = single ? v4f : v2d;
    std::string intrinsic = std::string(single ? "llvm.x86.sse.cvt" : "llvm.x86.sse2.cvt") + (truncate ? "t" : "") + (single ? "ss2si" : "sd2si") + (wide ? "64" : "");
    std::string iN = wide ? "i64" : "i32";
    return Value{sseCall(sseIntrinsic(intrinsic, iN, ll(in)), iN, ll(in) + " " + arg(0, in)), types.intType(wide ? 64 : 32)};
  }
  if (name == "_mm_cvttps_epi32" || name == "_mm_cvtpd_epi32" || name == "_mm_cvttpd_epi32")
  {
    need(1);
    const Ty* in = name == "_mm_cvttps_epi32" ? v4f : v2d;
    std::string intrinsic = name == "_mm_cvttps_epi32" ? "llvm.x86.sse2.cvttps2dq" : name == "_mm_cvtpd_epi32" ? "llvm.x86.sse2.cvtpd2dq" : "llvm.x86.sse2.cvttpd2dq";
    std::string i = sseIntrinsic(intrinsic, ll(v4i), ll(in));
    return asInt(sseCall(i, ll(v4i), ll(in) + " " + arg(0, in)), v4i);
  }
  if (name == "_mm_cvtepi32_pd")
  {
    need(1);
    std::string low = newTemp(), r = newTemp();
    append(fn, "  ", low, " = shufflevector ", ll(v4i), " ", arg(0, v4i), ", ", ll(v4i), " undef, <2 x i32> <i32 0, i32 1>\n");
    append(fn, "  ", r, " = sitofp <2 x i32> ", low, " to ", ll(v2d), "\n");
    return sseResult(r, v2d, c);
  }

  // --- set ---
  if (name == "_mm_setzero_ps")
    return sseResult("zeroinitializer", v4f, c);
  if (name == "_mm_setzero_pd")
    return sseResult("zeroinitializer", v2d, c);
  if ((name == "_mm_set1_epi8" || name == "_mm_set1_epi16" || name == "_mm_set1_epi64x") && lanes)
  {
    need(1);
    return asInt(splat(lanes), lanes);
  }
  if (name == "_mm_set1_ps1" || name == "_mm_set_ps1")
  {
    need(1);
    return sseResult(splat(v4f), v4f, c);
  }
  if (name == "_mm_set_ss" || name == "_mm_set_sd")
  {
    need(1);
    const Ty* vt = name == "_mm_set_ss" ? v4f : v2d;
    return sseResult(lowLane(vt, sseScalar(c->args[0], laneScalar(vt), c)), vt, c);
  }
  if (name == "_mm_setr_ps" || name == "_mm_setr_pd" || name == "_mm_setr_epi32" || name == "_mm_setr_epi16" || name == "_mm_setr_epi8" ||
      name == "_mm_set_epi16" || name == "_mm_set_epi8" || name == "_mm_set_epi64x")
  {
    const Ty* vt = name == "_mm_setr_ps" ? v4f : name == "_mm_setr_pd" ? v2d : lanes;
    need(vt->count);
    std::vector<size_t> order(vt->count);
    for (size_t i = 0; i < order.size(); ++i)
      order[i] = name.starts_with("_mm_setr") ? i : order.size() - 1 - i; // _mm_set_ lists the highest lane first
    std::string v = build(vt, order);
    return vt->inner->kind == TyKind::Float ? sseResult(v, vt, c) : asInt(v, vt);
  }

  // --- loads and stores ---
  if (name == "_mm_load_ps" || name == "_mm_load_pd" || name == "_mm_load_si128")
  {
    need(1);
    const Ty* vt = name == "_mm_load_ps" ? v4f : name == "_mm_load_pd" ? v2d : v4i;
    std::string r = newTemp();
    append(fn, "  ", r, " = load ", ll(vt), ", ptr ", rvalue(c->args[0]).text, ", align 16\n");
    return sseResult(r, vt, c);
  }
  if (name == "_mm_load_ss" || name == "_mm_load_sd" || name == "_mm_loadl_epi64" || name == "_mm_loadu_si16" || name == "_mm_loadu_si32" ||
      name == "_mm_loadu_si64")
  {
    need(1);
    const Ty* vt = name == "_mm_load_ss" ? v4f : name == "_mm_load_sd" ? v2d : name == "_mm_loadu_si16" ? v8i16 : name == "_mm_loadu_si32" ? v4i : v2i64;
    std::string s = newTemp();
    append(fn, "  ", s, " = load ", ll(laneScalar(vt)), ", ptr ", rvalue(c->args[0]).text, ", align 1\n");
    std::string v = lowLane(vt, s);
    return vt->inner->kind == TyKind::Float ? sseResult(v, vt, c) : asInt(v, vt);
  }
  if (name == "_mm_store_ps" || name == "_mm_store_pd" || name == "_mm_store_si128" || name == "_mm_storeu_si128")
  {
    need(2);
    const Ty* vt = name == "_mm_store_ps" ? v4f : name == "_mm_store_pd" ? v2d : v4i;
    std::string p = rvalue(c->args[0]).text, v = arg(1, vt);
    append(fn, "  store ", ll(vt), " ", v, ", ptr ", p, (name == "_mm_storeu_si128" ? ", align 1\n" : ", align 16\n"));
    return Value{"", types.voidType(), false};
  }
  if (name == "_mm_store_ss" || name == "_mm_store_sd" || name == "_mm_storel_pd" || name == "_mm_storeh_pd" || name == "_mm_storel_epi64" ||
      name == "_mm_storeu_si16" || name == "_mm_storeu_si32" || name == "_mm_storeu_si64")
  {
    need(2);
    const Ty* vt = name == "_mm_store_ss" ? v4f : suffix == "sd" || suffix == "pd" ? v2d : name == "_mm_storeu_si16" ? v8i16 : name == "_mm_storeu_si32" ? v4i : v2i64;
    std::string p = rvalue(c->args[0]).text, lane = extract(vt, arg(1, vt), name == "_mm_storeh_pd" ? 1 : 0);
    append(fn, "  store ", ll(laneScalar(vt)), " ", lane, ", ptr ", p, ", align 1\n");
    return Value{"", types.voidType(), false};
  }
  if (name == "_mm_loadl_pd" || name == "_mm_loadh_pd")
  {
    // The double at any address into the low or the high lane, the other lane the first operand's
    need(2);
    std::string a = arg(0, v2d), s = newTemp(), r = newTemp();
    append(fn, "  ", s, " = load double, ptr ", rvalue(c->args[1]).text, ", align 1\n");
    append(fn, "  ", r, " = insertelement ", ll(v2d), " ", a, ", double ", s, (name == "_mm_loadh_pd" ? ", i32 1\n" : ", i32 0\n"));
    return sseResult(r, v2d, c);
  }
  if (name == "_mm_loadr_ps" || name == "_mm_loadr_pd" || name == "_mm_storer_ps" || name == "_mm_storer_pd" || name == "_mm_store1_ps" ||
      name == "_mm_store_ps1" || name == "_mm_store1_pd" || name == "_mm_store_pd1")
  {
    // The lanes in reverse (loadr, storer), or the lowest in every one (store1, store_ps1), at an address aligned to 16
    bool loads = name.starts_with("_mm_loadr"), reversed = loads || name.starts_with("_mm_storer");
    need(loads ? 1 : 2);
    const Ty* vt = suffix.starts_with("ps") ? v4f : v2d;
    std::string p = rvalue(c->args[0]).text, v = loads ? newTemp() : arg(1, vt), r = newTemp();
    if (loads)
      append(fn, "  ", v, " = load ", ll(vt), ", ptr ", p, ", align 16\n");
    std::string mask = "<" + std::to_string(vt->count) + " x i32> <";
    for (uint32_t k = 0; k < vt->count; ++k)
      append(mask, (k ? ", i32 " : "i32 "), decimal(reversed ? vt->count - 1 - k : 0));
    append(fn, "  ", r, " = shufflevector ", ll(vt), " ", v, ", ", ll(vt), " undef, ", mask, ">\n");
    if (loads)
      return sseResult(r, vt, c);
    append(fn, "  store ", ll(vt), " ", r, ", ptr ", p, ", align 16\n");
    return Value{"", types.voidType(), false};
  }
  if (name == "_mm_lddqu_si128")
  {
    // SSE3's load at any address, by its own instruction (which may read the whole of the cache lines the bytes are in)
    need(1);
    sseExtension("sse3");
    std::string p = rvalue(c->args[0]).text;
    return asInt(sseCall(sseIntrinsic("llvm.x86.sse3.ldu.dq", ll(v16i8), "ptr"), ll(v16i8), "ptr " + p), v16i8);
  }
  if (name == "_mm_stream_load_si128")
  {
    // SSE4.1's load past the caches (movntdqa), nontemporal as clang's __builtin_nontemporal_load, at an address aligned to 16
    need(1);
    sseExtension("sse4.1");
    std::string r = newTemp();
    append(fn, "  ", r, " = load ", ll(v4i), ", ptr ", rvalue(c->args[0]).text, ", align 16, !nontemporal !{i32 1}\n");
    return sseResult(r, v4i, c);
  }
  if (name == "_mm_maskmoveu_si128")
  {
    // The bytes whose byte in the second operand has its top bit set, stored at any address past the caches; the others not
    need(3);
    std::string v = arg(0, v16i8), mask = arg(1, v16i8), p = rvalue(c->args[2]).text;
    append(fn, "  call void ", sseIntrinsic("llvm.x86.sse2.maskmov.dqu", "void", ll(v16i8) + ", " + ll(v16i8) + ", ptr"), "(", ll(v16i8), " ", v, ", ",
          ll(v16i8), " ", mask, ", ptr ", p, ")\n");
    return Value{"", types.voidType(), false};
  }
  if (name == "_mm_clflush")
  {
    need(1);
    std::string p = rvalue(c->args[0]).text;
    append(fn, "  call void ", sseIntrinsic("llvm.x86.sse2.clflush", "void", "ptr"), "(ptr ", p, ")\n");
    return Value{"", types.voidType(), false};
  }
  // Half a register at an __m64 pointer (MMX's type, here the place of two floats), unaligned as clang's packed struct
  // reads it: _mm_loadh_pi and _mm_loadl_pi put the two floats in the high or the low half of a, the other half a's,
  // and _mm_storeh_pi and _mm_storel_pi store that half (Unreal Engine's VectorLoadTwoPairsFloat and VectorStoreFloat3).
  if (name == "_mm_loadh_pi" || name == "_mm_loadl_pi")
  {
    need(2);
    std::string a = arg(0, v4f), pair = newTemp(), wide = newTemp(), r = newTemp();
    append(fn, "  ", pair, " = load <2 x float>, ptr ", rvalue(c->args[1]).text, ", align 1\n");
    append(fn, "  ", wide, " = shufflevector <2 x float> ", pair, ", <2 x float> undef, <4 x i32> <i32 0, i32 1, i32 0, i32 1>\n");
    append(fn, "  ", r, " = shufflevector ", ll(v4f), " ", a, ", ", ll(v4f), " ", wide,
          (name == "_mm_loadh_pi" ? ", <4 x i32> <i32 0, i32 1, i32 4, i32 5>\n" : ", <4 x i32> <i32 4, i32 5, i32 2, i32 3>\n"));
    return sseResult(r, v4f, c);
  }
  if (name == "_mm_storeh_pi" || name == "_mm_storel_pi")
  {
    need(2);
    std::string p = rvalue(c->args[0]).text, a = arg(1, v4f), half = newTemp();
    append(fn, "  ", half, " = shufflevector ", ll(v4f), " ", a, ", ", ll(v4f), " undef",
          (name == "_mm_storeh_pi" ? ", <2 x i32> <i32 2, i32 3>\n" : ", <2 x i32> <i32 0, i32 1>\n"));
    append(fn, "  store <2 x float> ", half, ", ptr ", p, ", align 1\n");
    return Value{"", types.voidType(), false};
  }

  // --- the lowest lane only (the others from the first operand) ---
  if (name == "_mm_add_ss" || name == "_mm_sub_ss" || name == "_mm_mul_ss" || name == "_mm_div_ss" ||
      name == "_mm_add_sd" || name == "_mm_sub_sd" || name == "_mm_mul_sd" || name == "_mm_div_sd")
  {
    need(2);
    const Ty* vt = suffix == "ss" ? v4f : v2d;
    std::string a = arg(0, vt), b = arg(1, vt);
    std::string x = extract(vt, a, 0), y = extract(vt, b, 0);
    std::string op = name.substr(4, 3) == "add" ? "fadd" : name.substr(4, 3) == "sub" ? "fsub" : name.substr(4, 3) == "mul" ? "fmul" : "fdiv";
    std::string v = sseBinOp(op, ll(laneScalar(vt)), x, y), r = newTemp();
    append(fn, "  ", r, " = insertelement ", ll(vt), " ", a, ", ", ll(laneScalar(vt)), " ", v, ", i32 0\n");
    return sseResult(r, vt, c);
  }
  if (name == "_mm_max_ss" || name == "_mm_min_ss" || name == "_mm_max_sd" || name == "_mm_min_sd")
  {
    need(2);
    const Ty* vt = suffix == "ss" ? v4f : v2d;
    std::string intrinsic = std::string("llvm.x86.") + (suffix == "ss" ? "sse." : "sse2.") + name.substr(4, 3) + "." + suffix;
    return sseResult(call2(intrinsic, vt, vt, arg(0, vt), arg(1, vt)), vt, c);
  }
  if (name == "_mm_rcp_ss" || name == "_mm_rsqrt_ss")
  {
    need(1);
    std::string intrinsic = "llvm.x86.sse." + name.substr(4, name.size() - 7) + ".ss";
    std::string i = sseIntrinsic(intrinsic, ll(v4f), ll(v4f));
    return sseResult(sseCall(i, ll(v4f), ll(v4f) + " " + arg(0, v4f)), v4f, c);
  }

  // --- compares of the lowest lane, the other lanes the first operand's, and the packed ones that negate a compare
  // or ask for order (the packed eq, lt, le, gt, ge and neq are sseBuiltin's): all ones where true, a NaN false to an
  // ordered compare and true to a negated or unordered one (_mm_cmpngt_ss(a, b) is !(a > b), fcmp ule); _mm_cmp_ps and
  // its like take the compare as an immediate, SSE's eight, or one of AVX's 32 (whose signaling forms compare the same) ---
  if (name.starts_with("_mm_cmp") && (suffix == "ss" || suffix == "sd" || suffix == "ps" || suffix == "pd"))
  {
    static const std::pair<std::string_view, const char*> predicates[] = {
      {"eq", "oeq"},  {"lt", "olt"},  {"le", "ole"},  {"gt", "ogt"},  {"ge", "oge"},  {"neq", "une"},
      {"nlt", "uge"}, {"nle", "ugt"}, {"ngt", "ule"}, {"nge", "ult"}, {"ord", "ord"}, {"unord", "uno"}};
    static const char* const immediates[16] = {"oeq", "olt", "ole", "uno", "une", "uge", "ugt", "ord",   // _CMP_EQ_OQ, ...
                                               "ueq", "ult", "ule", "false", "one", "oge", "ogt", "true"}; // _CMP_EQ_UQ, ...
    std::string_view kind = std::string_view(name).substr(7, name.size() - 10); // (_mm_cmp, _ss)
    const char* predicate = nullptr;
    for (auto [known, p] : predicates)
      if (kind == known)
        predicate = p;
    if (name.size() == 10) // (_mm_cmp_ss)
    {
      need(3);
      int64_t immediate = constArg(2);
      if (immediate < 0 || immediate > 31)
        fail(c, name + " with the compare " + std::to_string(immediate) + ", which is none of the instruction's 32");
      if (immediate > 7)
        requireX86(7, name + " with a compare past SSE's eight", c);
      predicate = immediates[immediate & 15];
    }
    if (predicate)
    {
      need(2);
      bool single = suffix == "ss" || suffix == "ps";
      const Ty* vt = single ? v4f : v2d;
      std::string a = arg(0, vt), b = arg(1, vt), cmp = newTemp(), mask = newTemp(), r = newTemp();
      if (suffix == "ss" || suffix == "sd")
      {
        std::string x = extract(vt, a, 0), y = extract(vt, b, 0), lane = newTemp(), iN = single ? "i32" : "i64";
        append(fn, "  ", cmp, " = fcmp ", predicate, " ", ll(laneScalar(vt)), " ", x, ", ", y, "\n");
        append(fn, "  ", mask, " = sext i1 ", cmp, " to ", iN, "\n");
        append(fn, "  ", lane, " = bitcast ", iN, " ", mask, " to ", ll(laneScalar(vt)), "\n");
        append(fn, "  ", r, " = insertelement ", ll(vt), " ", a, ", ", ll(laneScalar(vt)), " ", lane, ", i32 0\n");
        return sseResult(r, vt, c);
      }
      const Ty* masks = single ? v4i : v2i64;
      append(fn, "  ", cmp, " = fcmp ", predicate, " ", ll(vt), " ", a, ", ", b, "\n");
      append(fn, "  ", mask, " = sext <", decimal(vt->count), " x i1> ", cmp, " to ", ll(masks), "\n");
      append(fn, "  ", r, " = bitcast ", ll(masks), " ", mask, " to ", ll(vt), "\n");
      return sseResult(r, vt, c);
    }
  }

  if ((name.starts_with("_mm_comi") || name.starts_with("_mm_ucomi")) && (suffix == "ss" || suffix == "sd"))
  {
    // The compare of the lowest lanes as an int, 1 where true: a NaN false to all but neq (comineq and ucomineq, true); comi
    // raises the invalid exception for a quiet NaN too, ucomi for a signaling one alone
    std::string operation = name.substr(4, name.size() - 7); // ("ucomieq")
    std::string_view kind = std::string_view(operation).substr(operation[0] == 'u' ? 5 : 4);
    if (kind == "eq" || kind == "lt" || kind == "le" || kind == "gt" || kind == "ge" || kind == "neq")
    {
      need(2);
      const Ty* vt = suffix == "ss" ? v4f : v2d;
      std::string a = arg(0, vt), b = arg(1, vt);
      std::string i = sseIntrinsic((vt == v4f ? "llvm.x86.sse." : "llvm.x86.sse2.") + operation + "." + suffix, "i32", ll(vt) + ", " + ll(vt));
      return Value{sseCall(i, "i32", ll(vt) + " " + a + ", " + ll(vt) + " " + b), types.intType(32)};
    }
  }

  // --- an integer, or a value of the other precision, converted into the lowest lane, the others the first operand's:
  // rounded to nearest even as the instructions are in the default rounding mode (sitofp, as clang's `__a[0] = __b`),
  // _mm_cvtsd_ss by the current one (the instruction's intrinsic, as clang's) ---
  if (name == "_mm_cvtsi32_ss" || name == "_mm_cvt_si2ss" || name == "_mm_cvtsi64_ss" || name == "_mm_cvtsi64x_ss" ||
      name == "_mm_cvtsi32_sd" || name == "_mm_cvtsi64_sd" || name == "_mm_cvtsi64x_sd")
  {
    need(2);
    const Ty* vt = name.ends_with("ss") ? v4f : v2d; // (_mm_cvt_si2ss)
    bool wide = name.find("64") != std::string::npos;
    std::string a = arg(0, vt), i = sseScalar(c->args[1], types.intType(wide ? 64 : 32), c), f = newTemp(), r = newTemp();
    fn += "  " + f + " = sitofp " + (wide ? "i64 " : "i32 ") + i + " to " + ll(laneScalar(vt)) + "\n";
    append(fn, "  ", r, " = insertelement ", ll(vt), " ", a, ", ", ll(laneScalar(vt)), " ", f, ", i32 0\n");
    return sseResult(r, vt, c);
  }
  if (name == "_mm_cvtss_sd")
  {
    need(2);
    std::string a = arg(0, v2d), x = extract(v4f, arg(1, v4f), 0), f = newTemp(), r = newTemp();
    append(fn, "  ", f, " = fpext float ", x, " to double\n");
    append(fn, "  ", r, " = insertelement ", ll(v2d), " ", a, ", double ", f, ", i32 0\n");
    return sseResult(r, v2d, c);
  }
  if (name == "_mm_cvtsd_ss")
  {
    need(2);
    std::string a = arg(0, v4f), b = arg(1, v2d);
    std::string i = sseIntrinsic("llvm.x86.sse2.cvtsd2ss", ll(v4f), ll(v4f) + ", " + ll(v2d));
    return sseResult(sseCall(i, ll(v4f), ll(v4f) + " " + a + ", " + ll(v2d) + " " + b), v4f, c);
  }

  // --- stores past the caches (movntps, movntpd, movntdq, movnti), nontemporal as clang's __builtin_nontemporal_store
  // makes them, the vectors' at an address aligned to 16 ---
  if (name == "_mm_stream_ps" || name == "_mm_stream_pd" || name == "_mm_stream_si128" || name == "_mm_stream_si32" ||
      name == "_mm_stream_si64")
  {
    need(2);
    std::string p = rvalue(c->args[0]).text;
    if (suffix == "si32" || suffix == "si64")
    {
      int bits = suffix == "si32" ? 32 : 64;
      std::string v = sseScalar(c->args[1], types.intType(bits), c);
      append(fn, "  store i", decimal(bits), " ", v, ", ptr ", p, ", align 1, !nontemporal !{i32 1}\n");
      return Value{"", types.voidType(), false};
    }
    const Ty* vt = suffix == "ps" ? v4f : suffix == "pd" ? v2d : v4i;
    std::string v = arg(1, vt);
    append(fn, "  store ", ll(vt), " ", v, ", ptr ", p, ", align 16, !nontemporal !{i32 1}\n");
    return Value{"", types.voidType(), false};
  }
  // --- the control register and cache hints ---
  if (name == "_mm_getcsr")
  {
    std::string slot = "%v" + std::to_string(temp++), r = newTemp();
    append(allocas, "  ", slot, " = alloca i32\n");
    append(fn, "  call void ", sseIntrinsic("llvm.x86.sse.stmxcsr", "void", "ptr"), "(ptr ", slot, ")\n");
    append(fn, "  ", r, " = load i32, ptr ", slot, "\n");
    return Value{r, types.intType(32, true)};
  }
  if (name == "_mm_prefetch")
  {
    need(2);
    int64_t hint = constArg(1); // _MM_HINT_T0 3 ... _MM_HINT_NTA 0: the locality
    std::string i = sseIntrinsic("llvm.prefetch.p0", "void", "ptr, i32, i32, i32");
    fn += "  call void " + i + "(ptr " + convert(rvalue(c->args[0]), types.pointer(types.voidType()), c, true).text + ", i32 0, i32 " + // (its `const char*`)
          std::to_string(hint & 3) + ", i32 1)\n";
    return Value{"", types.voidType(), false};
  }
  if (name == "_mm_setcsr")
  {
    need(1);
    return sseSetControl(sseScalar(c->args[0], types.intType(32, true), c));
  }
  if (name == "_mm_sfence" || name == "_mm_lfence" || name == "_mm_mfence" || name == "_mm_pause")
  {
    // The fences and the spin-loop hint, each its instruction (clang's headers and MSVC's declare them for the compiler)
    std::string intrinsic = name == "_mm_sfence" ? "llvm.x86.sse.sfence" : "llvm.x86.sse2." + name.substr(4);
    append(fn, "  call void ", sseIntrinsic(intrinsic, "void", ""), "()\n");
    return Value{"", types.voidType(), false};
  }

  // --- moves between halves and lanes ---
  if (name == "_mm_movehl_ps" || name == "_mm_movelh_ps" || name == "_mm_move_ss" || name == "_mm_move_sd")
  {
    // movehl: b's high half, then a's; movelh: a's low half, then b's; move_ss and move_sd: b's lowest lane, then a's
    need(2);
    const Ty* vt = name == "_mm_move_sd" ? v2d : v4f;
    std::string a = arg(0, vt), b = arg(1, vt), r = newTemp();
    const char* mask = name == "_mm_movehl_ps" ? "<4 x i32> <i32 6, i32 7, i32 2, i32 3>" : name == "_mm_movelh_ps" ? "<4 x i32> <i32 0, i32 1, i32 4, i32 5>"
                     : name == "_mm_move_ss" ? "<4 x i32> <i32 4, i32 1, i32 2, i32 3>" : "<2 x i32> <i32 2, i32 1>";
    append(fn, "  ", r, " = shufflevector ", ll(vt), " ", a, ", ", ll(vt), " ", b, ", ", mask, "\n");
    return sseResult(r, vt, c);
  }
  if (name == "_mm_move_epi64")
  {
    // The low lane, the high one zero
    need(1);
    return asInt(lowLane(v2i64, extract(v2i64, arg(0, v2i64), 0)), v2i64);
  }
  if (name == "_mm_movehdup_ps" || name == "_mm_moveldup_ps" || name == "_mm_movedup_pd")
  {
    // SSE3's: the odd lanes, the even ones, the low double, each twice
    need(1);
    const Ty* vt = name == "_mm_movedup_pd" ? v2d : v4f;
    std::string a = arg(0, vt), r = newTemp();
    const char* mask = name == "_mm_movehdup_ps" ? "<4 x i32> <i32 1, i32 1, i32 3, i32 3>" : name == "_mm_moveldup_ps" ? "<4 x i32> <i32 0, i32 0, i32 2, i32 2>"
                                                                                       : "<2 x i32> zeroinitializer";
    append(fn, "  ", r, " = shufflevector ", ll(vt), " ", a, ", ", ll(vt), " undef, ", mask, "\n");
    return sseResult(r, vt, c);
  }
  if (name == "_mm_sqrt_ss" || name == "_mm_sqrt_sd")
  {
    // The square root of the lowest lane, the others the first operand's: _mm_sqrt_sd(a, b) takes the root of b's
    const Ty* vt = name == "_mm_sqrt_ss" ? v4f : v2d;
    need(vt == v4f ? 1 : 2);
    std::string a = arg(0, vt), from = vt == v4f ? a : arg(1, vt);
    std::string x = extract(vt, from, 0), scalar = ll(laneScalar(vt));
    std::string root = sseCall(sseIntrinsic("llvm.sqrt." + std::string(vt == v4f ? "f32" : "f64"), scalar, scalar), scalar, scalar + " " + x), r = newTemp();
    append(fn, "  ", r, " = insertelement ", ll(vt), " ", a, ", ", scalar, " ", root, ", i32 0\n");
    return sseResult(r, vt, c);
  }
  if (name == "_mm_load1_ps" || name == "_mm_load_ps1" || name == "_mm_load1_pd" || name == "_mm_load_pd1" || name == "_mm_loaddup_pd")
  {
    // A float or a double at any address in every lane
    need(1);
    const Ty* vt = name.ends_with("ps") || name.ends_with("ps1") ? v4f : v2d;
    std::string s = newTemp(), one = newTemp(), all = newTemp();
    append(fn, "  ", s, " = load ", ll(laneScalar(vt)), ", ptr ", rvalue(c->args[0]).text, ", align 1\n");
    append(fn, "  ", one, " = insertelement ", ll(vt), " undef, ", ll(laneScalar(vt)), " ", s, ", i32 0\n");
    append(fn, "  ", all, " = shufflevector ", ll(vt), " ", one, ", ", ll(vt), " undef, <", decimal(vt->count), " x i32> zeroinitializer\n");
    return sseResult(all, vt, c);
  }

  // --- SSSE3: absolute values and the byte shuffle ---
  if (name == "_mm_abs_epi8" || name == "_mm_abs_epi16" || name == "_mm_abs_epi32")
  {
    // The lowest value stays itself (the instruction's wrap: llvm.abs with no poison for it)
    need(1);
    std::string a = arg(0, lanes);
    std::string i = sseIntrinsic("llvm.abs." + vecName(lanes), ll(lanes), ll(lanes) + ", i1");
    return asInt(sseCall(i, ll(lanes), ll(lanes) + " " + a + ", i1 false"), lanes);
  }
  if (name == "_mm_shuffle_epi8")
  {
    // pshufb: byte i is a's byte at b's byte i's low four bits, or 0 where its top bit is set
    need(2);
    sseExtension("ssse3");
    std::string a = arg(0, v16i8), b = arg(1, v16i8);
    return asInt(call2("llvm.x86.ssse3.pshuf.b.128", v16i8, v16i8, a, b), v16i8);
  }

  // --- SSE4.1 ---
  if (name.starts_with("_mm_cvtepi") || name.starts_with("_mm_cvtepu"))
  {
    // The low lanes widened by sign (epi) or by zero (epu): _mm_cvtep[iu]FROM_epiTO
    size_t under = name.find('_', 9);
    int from = std::atoi(name.c_str() + 10), to = under != std::string::npos && name.compare(under, 4, "_epi") == 0 ? std::atoi(name.c_str() + under + 4) : 0;
    if ((from == 8 || from == 16 || from == 32) && (to == 16 || to == 32 || to == 64) && to > from)
    {
      need(1);
      const Ty* in = from == 8 ? v16i8 : from == 16 ? v8i16 : v4i;
      const Ty* out = to == 16 ? v8i16 : to == 32 ? v4i : v2i64;
      std::string count = std::to_string(out->count), narrow = "<" + count + " x i" + std::to_string(from) + ">";
      std::string mask = "<" + count + " x i32> <";
      for (uint32_t k = 0; k < out->count; ++k)
        append(mask, (k ? ", i32 " : "i32 "), decimal(k));
      std::string a = arg(0, in), low = newTemp(), r = newTemp();
      append(fn, "  ", low, " = shufflevector ", ll(in), " ", a, ", ", ll(in), " undef, ", mask, ">\n");
      append(fn, "  ", r, " = ", (name[9] == 'i' ? "sext " : "zext "), narrow, " ", low, " to ", ll(out), "\n");
      return asInt(r, out);
    }
  }
  if (name == "_mm_round_ps" || name == "_mm_round_pd" || name == "_mm_floor_ps" || name == "_mm_floor_pd" || name == "_mm_ceil_ps" ||
      name == "_mm_ceil_pd")
  {
    // roundps and roundpd by the immediate's mode (_MM_FROUND_*: to nearest, down, up, toward zero, or the control
    // register's), floor and ceil its modes 1 and 2 with the precision exception
    const Ty* vt = suffix == "ps" ? v4f : v2d;
    bool rounded = name.starts_with("_mm_round");
    need(rounded ? 2 : 1);
    sseExtension("sse4.1");
    std::string a = arg(0, vt);
    int64_t mode = rounded ? constArg(1) : name.starts_with("_mm_floor") ? 1 : 2;
    std::string i = sseIntrinsic(vt == v4f ? "llvm.x86.sse41.round.ps" : "llvm.x86.sse41.round.pd", ll(vt), ll(vt) + ", i32");
    return sseResult(sseCall(i, ll(vt), ll(vt) + " " + a + ", i32 " + std::to_string(mode)), vt, c);
  }
  if (name == "_mm_round_ss" || name == "_mm_round_sd" || name == "_mm_floor_ss" || name == "_mm_floor_sd" || name == "_mm_ceil_ss" ||
      name == "_mm_ceil_sd")
  {
    // The second operand's lowest lane rounded by the same modes, the others the first's
    const Ty* vt = suffix == "ss" ? v4f : v2d;
    bool rounded = name.starts_with("_mm_round");
    need(rounded ? 3 : 2);
    sseExtension("sse4.1");
    std::string a = arg(0, vt), b = arg(1, vt);
    int64_t mode = rounded ? constArg(2) : name.starts_with("_mm_floor") ? 1 : 2;
    std::string i = sseIntrinsic(vt == v4f ? "llvm.x86.sse41.round.ss" : "llvm.x86.sse41.round.sd", ll(vt), ll(vt) + ", " + ll(vt) + ", i32");
    return sseResult(sseCall(i, ll(vt), ll(vt) + " " + a + ", " + ll(vt) + " " + b + ", i32 " + std::to_string(mode)), vt, c);
  }
  if (name == "_mm_blendv_epi8" || name == "_mm_blendv_ps" || name == "_mm_blendv_pd")
  {
    // A lane (a byte of blendv_epi8's) from b where the third operand's has its top bit set, else from a
    need(3);
    sseExtension("sse4.1");
    const Ty* vt = suffix == "ps" ? v4f : suffix == "pd" ? v2d : v16i8;
    std::string a = arg(0, vt), b = arg(1, vt), chosen = arg(2, vt), t = ll(vt);
    std::string i = sseIntrinsic(vt == v4f ? "llvm.x86.sse41.blendvps" : vt == v2d ? "llvm.x86.sse41.blendvpd" : "llvm.x86.sse41.pblendvb", t,
                                 t + ", " + t + ", " + t);
    std::string r = sseCall(i, t, t + " " + a + ", " + t + " " + b + ", " + t + " " + chosen);
    return vt == v16i8 ? asInt(r, vt) : sseResult(r, vt, c);
  }
  if (name == "_mm_dp_ps" || name == "_mm_dp_pd" || name == "_mm_mpsadbw_epu8")
  {
    // dp: the sum of the products of the lanes that the immediate's high four bits name, in those its low four name, the
    // others 0. mpsadbw: the eight sums of the differences of four of b's bytes (from the immediate's low two bits'
    // fourfold on) to four of a's, a's next byte each time (from its third bit's fourfold on)
    need(3);
    sseExtension("sse4.1");
    const Ty* in = suffix == "ps" ? v4f : suffix == "pd" ? v2d : v16i8;
    const Ty* out = in == v16i8 ? v8i16 : in;
    std::string a = arg(0, in), b = arg(1, in);
    std::string i = sseIntrinsic(in == v4f ? "llvm.x86.sse41.dpps" : in == v2d ? "llvm.x86.sse41.dppd" : "llvm.x86.sse41.mpsadbw", ll(out),
                                 ll(in) + ", " + ll(in) + ", i8");
    std::string r = sseCall(i, ll(out), ll(in) + " " + a + ", " + ll(in) + " " + b + ", i8 " + std::to_string(constArg(2) & 0xFF));
    return in == v16i8 ? asInt(r, out) : sseResult(r, out, c);
  }
  if (name == "_mm_minpos_epu16")
  {
    // The lowest of the eight unsigned lanes, its index (the first's of equal ones) in the next lane, the others 0
    need(1);
    sseExtension("sse4.1");
    std::string a = arg(0, v8i16);
    return asInt(sseCall(sseIntrinsic("llvm.x86.sse41.phminposuw", ll(v8i16), ll(v8i16)), ll(v8i16), ll(v8i16) + " " + a), v8i16);
  }
  if (name == "_mm_blend_ps" || name == "_mm_blend_pd" || name == "_mm_blend_epi16")
  {
    // Lane k from b where the immediate's bit k is set, else from a
    need(3);
    const Ty* vt = name == "_mm_blend_ps" ? v4f : name == "_mm_blend_pd" ? v2d : v8i16;
    std::string a = arg(0, vt), b = arg(1, vt);
    int64_t bits = constArg(2);
    std::string mask = "<" + std::to_string(vt->count) + " x i32> <", r = newTemp();
    for (uint32_t k = 0; k < vt->count; ++k)
      append(mask, (k ? ", i32 " : "i32 "), decimal((bits >> k) & 1 ? vt->count + k : k));
    append(fn, "  ", r, " = shufflevector ", ll(vt), " ", a, ", ", ll(vt), " ", b, ", ", mask, ">\n");
    return vt == v8i16 ? asInt(r, vt) : sseResult(r, vt, c);
  }
  if (name == "_mm_insert_ps")
  {
    // b's lane imm[7:6] into a's lane imm[5:4], then the lanes of imm[3:0] zero
    need(3);
    std::string a = arg(0, v4f), b = arg(1, v4f);
    int64_t imm = constArg(2);
    std::string lane = extract(v4f, b, int((imm >> 6) & 3)), placed = newTemp(), r = newTemp();
    append(fn, "  ", placed, " = insertelement ", ll(v4f), " ", a, ", float ", lane, ", i32 ", decimal((imm >> 4) & 3), "\n");
    std::string mask = "<4 x i32> <";
    for (int k = 0; k < 4; ++k)
      append(mask, (k ? ", i32 " : "i32 "), decimal((imm >> k) & 1 ? 4 : k)); // (4: the zero vector's)
    append(fn, "  ", r, " = shufflevector ", ll(v4f), " ", placed, ", ", ll(v4f), " zeroinitializer, ", mask, ">\n");
    return sseResult(r, v4f, c);
  }
  if (name == "_mm_extract_epi8" || name == "_mm_extract_epi32" || name == "_mm_extract_epi64" || name == "_mm_extract_ps")
  {
    // A lane (the immediate's low bits, as the instruction reads them): a byte zero-extended to an int, a float's bits
    need(2);
    const Ty* vt = name == "_mm_extract_ps" ? v4f : lanes;
    std::string v = extract(vt, arg(0, vt), int(constArg(1) & (vt->count - 1)));
    if (name == "_mm_extract_epi64" || name == "_mm_extract_epi32")
      return Value{v, types.intType(name == "_mm_extract_epi64" ? 64 : 32)};
    std::string r = newTemp();
    append(fn, "  ", r, " = ", (name == "_mm_extract_epi8" ? "zext i8 " + v + " to i32\n" : "bitcast float " + v + " to i32\n"));
    return Value{r, types.intType(32)};
  }
  if (name == "_mm_insert_epi8" || name == "_mm_insert_epi32" || name == "_mm_insert_epi64")
  {
    // The integer, narrowed to the lane, into the lane the immediate's low bits name
    need(3);
    std::string a = arg(0, lanes);
    std::string value = sseScalar(c->args[1], laneScalar(lanes), c), r = newTemp();
    fn += "  " + r + " = insertelement " + ll(lanes) + " " + a + ", " + ll(laneScalar(lanes)) + " " + value + ", i32 " +
          std::to_string(constArg(2) & (lanes->count - 1)) + "\n";
    return asInt(r, lanes);
  }

  // --- AES-NI and SHA ---
  if (name == "_mm_aesenc_si128" || name == "_mm_aesenclast_si128" || name == "_mm_aesdec_si128" || name == "_mm_aesdeclast_si128" ||
      name == "_mm_aesimc_si128" || name == "_mm_aeskeygenassist_si128")
  {
    // A round of encryption or decryption, the last one, the inverse mix of a round key, a key's expansion by a round constant
    std::string operation = name.substr(4, name.size() - 10); // (between _mm_ and _si128)
    sseExtension("aes");
    if (operation == "aesimc")
    {
      need(1);
      std::string a = arg(0, v2i64);
      std::string i = sseIntrinsic("llvm.x86.aesni.aesimc", ll(v2i64), ll(v2i64));
      return asInt(sseCall(i, ll(v2i64), ll(v2i64) + " " + a), v2i64);
    }
    need(2);
    std::string a = arg(0, v2i64);
    if (operation == "aeskeygenassist")
    {
      std::string i = sseIntrinsic("llvm.x86.aesni.aeskeygenassist", ll(v2i64), ll(v2i64) + ", i8");
      return asInt(sseCall(i, ll(v2i64), ll(v2i64) + " " + a + ", i8 " + std::to_string(constArg(1) & 0xFF)), v2i64);
    }
    std::string key = arg(1, v2i64);
    return asInt(call2("llvm.x86.aesni." + operation, v2i64, v2i64, a, key), v2i64);
  }
  if (name == "_mm_sha1rnds4_epu32" || name == "_mm_sha1nexte_epu32" || name == "_mm_sha1msg1_epu32" || name == "_mm_sha1msg2_epu32")
  {
    // Four rounds of SHA-1 by the immediate's function, the next E, the message schedule's two steps
    std::string operation = name.substr(4, name.size() - 10); // (between _mm_ and _epu32)
    sseExtension("sha");
    need(operation == "sha1rnds4" ? 3 : 2);
    std::string a = arg(0, v4i), b = arg(1, v4i);
    if (operation == "sha1rnds4")
    {
      std::string i = sseIntrinsic("llvm.x86.sha1rnds4", ll(v4i), ll(v4i) + ", " + ll(v4i) + ", i8");
      return asInt(sseCall(i, ll(v4i), ll(v4i) + " " + a + ", " + ll(v4i) + " " + b + ", i8 " + std::to_string(constArg(2) & 3)), v4i);
    }
    return asInt(call2("llvm.x86." + operation, v4i, v4i, a, b), v4i);
  }
  if (name == "_mm_sha256rnds2_epu32" || name == "_mm_sha256msg1_epu32" || name == "_mm_sha256msg2_epu32")
  {
    // Two rounds of SHA-256 by the third's lower two words (message and constant), the message schedule's two steps
    std::string operation = name.substr(4, name.size() - 10); // (between _mm_ and _epu32)
    sseExtension("sha");
    need(operation == "sha256rnds2" ? 3 : 2);
    std::string a = arg(0, v4i), b = arg(1, v4i);
    if (operation == "sha256rnds2")
    {
      std::string k = arg(2, v4i);
      std::string i = sseIntrinsic("llvm.x86.sha256rnds2", ll(v4i), ll(v4i) + ", " + ll(v4i) + ", " + ll(v4i));
      return asInt(sseCall(i, ll(v4i), ll(v4i) + " " + a + ", " + ll(v4i) + " " + b + ", " + ll(v4i) + " " + k), v4i);
    }
    return asInt(call2("llvm.x86." + operation, v4i, v4i, a, b), v4i);
  }
  if (name == "_mm_clmulepi64_si128")
  {
    // The carry-less product (GF(2)'s polynomials) of a 64-bit half of each, the immediate's bits 0 and 4 naming the halves
    need(3);
    sseExtension("pclmul");
    std::string a = arg(0, v2i64), b = arg(1, v2i64);
    std::string i = sseIntrinsic("llvm.x86.pclmulqdq", ll(v2i64), ll(v2i64) + ", " + ll(v2i64) + ", i8");
    return asInt(sseCall(i, ll(v2i64), ll(v2i64) + " " + a + ", " + ll(v2i64) + " " + b + ", i8 " +
                                         std::to_string(constArg(2) & 0xFF)), v2i64);
  }
  // --- SSE4.1's tests of bits under a mask (ptest) ---
  if (name == "_mm_testz_si128" || name == "_mm_testc_si128" || name == "_mm_testnzc_si128" || name == "_mm_test_all_zeros" ||
      name == "_mm_test_mix_ones_zeros" || name == "_mm_test_all_ones")
  {
    // 1 where a & b is all zero (testz, its zero flag), where ~a & b is (testc, its carry), where neither is (testnzc);
    // smmintrin.h's macros are the same tests: _mm_test_all_ones(v) the carry of v and all ones. OpenTTD's
    // viewport_sprite_sorter_sse4.cpp: clang's body of _mm_testz_si128 calls a builtin of its own ("a call that did not
    // resolve").
    bool ones = name == "_mm_test_all_ones";
    need(ones ? 1 : 2);
    sseExtension("sse4.1");
    std::string test = name == "_mm_testz_si128" || name == "_mm_test_all_zeros" ? "ptestz"
                       : name == "_mm_testc_si128" || ones                     ? "ptestc"
                                                                               : "ptestnzc";
    std::string a = arg(0, v2i64);
    std::string b = ones ? std::string("<i64 -1, i64 -1>") : arg(1, v2i64);
    std::string i = sseIntrinsic("llvm.x86.sse41." + test, "i32", ll(v2i64) + ", " + ll(v2i64));
    return Value{sseCall(i, "i32", ll(v2i64) + " " + a + ", " + ll(v2i64) + " " + b), types.intType(32)};
  }
  // --- SSE4.2's string comparisons, and its CRC ---
  if (name == "_mm_crc32_u8" || name == "_mm_crc32_u16" || name == "_mm_crc32_u32" || name == "_mm_crc32_u64")
  {
    // The CRC-32C (Castagnoli's polynomial) in the first operand with the 1, 2, 4 or 8 bytes of the second added; an
    // unsigned long long for eight, its high half 0. LLVM has the instruction as an extension of its own.
    need(2);
    sseExtension("crc32");
    std::string bits = suffix.substr(1);
    const Ty* crc = types.intType(bits == "64" ? 64 : 32, true);
    std::string a = sseScalar(c->args[0], crc, c), b = sseScalar(c->args[1], types.intType(std::atoi(bits.c_str()), true), c);
    std::string i = sseIntrinsic("llvm.x86.sse42.crc32." + (bits == "64" ? "64.64" : "32." + bits), ll(crc), ll(crc) + ", i" + bits);
    return Value{sseCall(i, ll(crc), ll(crc) + " " + a + ", i" + bits + " " + b), crc};
  }
  if (name.size() == 12 && (name.starts_with("_mm_cmpistr") || name.starts_with("_mm_cmpestr")) &&
      std::string_view("imacosz").find(name[11]) != std::string_view::npos)
  {
    // Two strings of 16 bytes (or 8 words) compared as the immediate says, their lengths implicit (each ends at its first
    // zero: cmpistr) or given beside them (cmpestr): the index of the first or last match (i), the matches as a mask (m), or
    // a flag of the comparison (a: no carry and no zero, c: carry, o: overflow, s: sign, z: zero). RapidJSON's whitespace skip.
    bool lengths = name[7] == 'e';
    char result = name[11];
    sseExtension("sse4.2");
    need(lengths ? 5 : 3);
    std::string intrinsic = std::string("llvm.x86.sse42.pcmp") + (lengths ? "e" : "i") +
                            (result == 'm' ? std::string("strm") : result == 'i' ? std::string("stri") : std::string("stri") + result) + "128";
    std::string ret = result == 'm' ? ll(v16i8) : "i32";
    std::string params, args;
    std::string a = arg(0, v16i8);
    if (lengths)
    {
      std::string lengthA = sseScalar(c->args[1], types.intType(32), c);
      std::string b = arg(2, v16i8);
      std::string lengthB = sseScalar(c->args[3], types.intType(32), c);
      params = ll(v16i8) + ", i32, " + ll(v16i8) + ", i32, i8";
      args = ll(v16i8) + " " + a + ", i32 " + lengthA + ", " + ll(v16i8) + " " + b + ", i32 " + lengthB + ", i8 " +
             std::to_string(constArg(4) & 0xFF);
    }
    else
    {
      std::string b = arg(1, v16i8);
      params = ll(v16i8) + ", " + ll(v16i8) + ", i8";
      args = ll(v16i8) + " " + a + ", " + ll(v16i8) + " " + b + ", i8 " + std::to_string(constArg(2) & 0xFF);
    }
    std::string r = sseCall(sseIntrinsic(intrinsic, ret, params), ret, args);
    if (result == 'm')
      return asInt(r, v16i8);
    return Value{r, types.intType(32)};
  }
  return std::nullopt; // not an SSE operation the code generator has
}

auto codegen::Emitter::mmx(const std::string& name, CallExpr* c) -> std::optional<Value>
{
  // MMX's registers are not used: each operation is LLVM's on the 64 bits as 8, 4, 2 or 1 lanes, which the x86 backend
  // builds with SSE2's instructions on the low half of an XMM register, as clang 20 builds them (LLVM 20 dropped MMX's
  // type); a shift, a pack and the high half of a product are SSE2's own on that half, for the hardware's results (a
  // count past the lanes' width, saturation).
  std::string suffix = name.substr(name.rfind('_') + 1);
  bool lanesNamed =
    suffix == "pi8" || suffix == "pu8" || suffix == "pi16" || suffix == "pu16" || suffix == "pi32" || suffix == "si64";
  if (!lanesNamed && name != "_mm_empty" && name != "_mm_cvtsi64_si32" && name != "_mm_cvtm64_si64" &&
      name != "_mm_cvtsi64_m64")
    return std::nullopt;
  const Ty* m64 = types.vectorType(types.intType(64), 1); // kpp's __m64, one int64 as clang's (GlobalScopeImpl's builtin)
  const Ty* v8i8 = types.vectorType(types.intType(8), 8);
  const Ty* v4i16 = types.vectorType(types.intType(16), 4);
  const Ty* v2i32 = types.vectorType(types.intType(32), 2);
  const Ty* lanes = suffix == "pi8" || suffix == "pu8" ? v8i8 : suffix == "pi16" || suffix == "pu16" ? v4i16
                  : suffix == "pi32" ? v2i32 : m64;
  auto ll = [&](const Ty* t) { return llType(t, c); };
  auto need = [&](size_t n)
  {
    if (c->args.size() < n)
      unsupported(c, name + " with " + std::to_string(c->args.size()) + " arguments");
  };
  // Argument i, an __m64, as the lanes vt (a vector of another size, an __m128's, is clang's error too)
  auto arg = [&](size_t i, const Ty* vt)
  {
    const Ty* given = c->args[i]->ty ? types.unqualified(types.stripRef(c->args[i]->ty)) : nullptr;
    if (given && given->kind == TyKind::Vector && given->inner && given->count * given->inner->bits != 64)
      unsupported(c, name + " given " + types.toString(given, &symbols) + ", which is no __m64");
    return sseArg(c->args[i], vt, c);
  };
  auto result = [&](const std::string& r, const Ty* vt) // an __m64: the lanes vt bitcast back
  {
    if (vt == m64)
      return sseResult(r, m64, c);
    std::string b = newTemp();
    append(fn, "  ", b, " = bitcast ", ll(vt), " ", r, " to ", ll(m64), "\n");
    return sseResult(b, m64, c);
  };
  auto indices = [](uint32_t from, uint32_t n)
  {
    std::string mask = "<" + std::to_string(n) + " x i32> <";
    for (uint32_t i = 0; i < n; ++i)
      append(mask, (i ? ", i32 " : "i32 "), decimal(from + i));
    return mask + ">";
  };
  // The 64 bits of vt's lanes as the low half of a 128-bit vector of them, `high` the high half, and that low half
  // again
  auto wide = [&](const Ty* vt) { return types.vectorType(vt->inner, vt->count * 2); };
  auto widen = [&](const Ty* vt, const std::string& v, const std::string& high)
  {
    std::string r = newTemp();
    append(fn, "  ", r, " = shufflevector ", ll(vt), " ", v, ", ", ll(vt), " ", high, ", ", indices(0, vt->count * 2),
          "\n");
    return r;
  };
  auto narrow = [&](const Ty* vt, const std::string& v)
  {
    std::string r = newTemp();
    append(fn, "  ", r, " = shufflevector ", ll(wide(vt)), " ", v, ", ", ll(wide(vt)), " undef, ", indices(0, vt->count),
          "\n");
    return r;
  };
  auto binary = [&](const std::string& op)
  {
    need(2);
    std::string a = arg(0, lanes), b = arg(1, lanes);
    return result(sseBinOp(op, ll(lanes), a, b), lanes);
  };

  // --- set forms and conversions (the arguments read in their order) ---
  if (name == "_mm_set_pi8" || name == "_mm_set_pi16" || name == "_mm_set_pi32" || name == "_mm_setr_pi8" ||
      name == "_mm_setr_pi16" || name == "_mm_setr_pi32")
  {
    need(lanes->count);
    std::vector<std::string> values;
    for (uint32_t i = 0; i < lanes->count; ++i)
      values.push_back(sseScalar(c->args[i], lanes->inner, c));
    bool reversed = name.starts_with("_mm_set_"); // (_mm_set_pi16(e3, e2, e1, e0): the last argument is lane 0)
    std::string vec = "undef";
    for (uint32_t i = 0; i < lanes->count; ++i)
    {
      std::string next = newTemp();
      append(fn, "  ", next, " = insertelement ", ll(lanes), " ", vec, ", ", ll(lanes->inner), " ",
            values[reversed ? lanes->count - 1 - i : i], ", i32 ", decimal(i), "\n");
      vec = next;
    }
    return result(vec, lanes);
  }
  if (name == "_mm_set1_pi8" || name == "_mm_set1_pi16" || name == "_mm_set1_pi32")
  {
    need(1);
    std::string s = sseScalar(c->args[0], lanes->inner, c), one = newTemp(), all = newTemp();
    append(fn, "  ", one, " = insertelement ", ll(lanes), " undef, ", ll(lanes->inner), " ", s, ", i32 0\n");
    std::string everyLane = "<" + std::to_string(lanes->count) + " x i32> zeroinitializer";
    append(fn, "  ", all, " = shufflevector ", ll(lanes), " ", one, ", ", ll(lanes), " undef, ", everyLane, "\n");
    return result(all, lanes);
  }
  if (name == "_mm_setzero_si64")
    return sseResult("zeroinitializer", m64, c);
  if (name == "_mm_cvtsi32_si64")
  {
    need(1);
    std::string s = sseScalar(c->args[0], types.intType(32), c), r = newTemp();
    append(fn, "  ", r, " = insertelement ", ll(v2i32), " zeroinitializer, i32 ", s, ", i32 0\n");
    return result(r, v2i32);
  }
  if (name == "_mm_cvtsi64_si32")
  {
    need(1);
    std::string v = arg(0, v2i32), r = newTemp();
    append(fn, "  ", r, " = extractelement ", ll(v2i32), " ", v, ", i32 0\n");
    return Value{r, types.intType(32), false};
  }
  if (name == "_mm_cvtm64_si64")
  {
    need(1);
    std::string v = arg(0, m64), r = newTemp();
    append(fn, "  ", r, " = bitcast ", ll(m64), " ", v, " to i64\n");
    return Value{r, types.intType(64), false};
  }
  if (name == "_mm_cvtsi64_m64")
  {
    need(1);
    std::string s = sseScalar(c->args[0], types.intType(64), c), r = newTemp();
    append(fn, "  ", r, " = bitcast i64 ", s, " to ", ll(m64), "\n");
    return sseResult(r, m64, c);
  }

  // --- lane arithmetic, wrapping and saturating, and the bitwise operations ---
  if (name == "_mm_add_pi8" || name == "_mm_add_pi16" || name == "_mm_add_pi32")
    return binary("add");
  if (name == "_mm_sub_pi8" || name == "_mm_sub_pi16" || name == "_mm_sub_pi32")
    return binary("sub");
  if (name == "_mm_mullo_pi16")
    return binary("mul");
  if (name == "_mm_and_si64")
    return binary("and");
  if (name == "_mm_or_si64")
    return binary("or");
  if (name == "_mm_xor_si64")
    return binary("xor");
  if (name == "_mm_andnot_si64")
  {
    need(2);
    std::string a = arg(0, lanes), b = arg(1, lanes), inverted = newTemp();
    append(fn, "  ", inverted, " = xor ", ll(lanes), " ", a, ", <i64 -1>\n");
    return result(sseBinOp("and", ll(lanes), inverted, b), lanes);
  }
  if (name == "_mm_adds_pi8" || name == "_mm_adds_pi16" || name == "_mm_adds_pu8" || name == "_mm_adds_pu16" ||
      name == "_mm_subs_pi8" || name == "_mm_subs_pi16" || name == "_mm_subs_pu8" || name == "_mm_subs_pu16")
  {
    need(2);
    std::string a = arg(0, lanes), b = arg(1, lanes);
    std::string op = std::string(suffix[1] == 'u' ? "u" : "s") + (name.starts_with("_mm_adds") ? "add" : "sub");
    std::string intrinsic = "llvm." + op + ".sat.v" + std::to_string(lanes->count) + "i" + std::to_string(lanes->inner->bits);
    std::string i = sseIntrinsic(intrinsic, ll(lanes), ll(lanes) + ", " + ll(lanes));
    return result(sseCall(i, ll(lanes), ll(lanes) + " " + a + ", " + ll(lanes) + " " + b), lanes);
  }
  if (name == "_mm_mulhi_pi16")
  {
    need(2);
    std::string a = widen(lanes, arg(0, lanes), "zeroinitializer");
    std::string b = widen(lanes, arg(1, lanes), "zeroinitializer");
    std::string w = ll(wide(lanes)), i = sseIntrinsic("llvm.x86.sse2.pmulh.w", w, w + ", " + w);
    return result(narrow(lanes, sseCall(i, w, w + " " + a + ", " + w + " " + b)), lanes);
  }

  // --- shifts by an int count: past the lanes' width zero, or the sign ---
  if (name == "_mm_slli_pi16" || name == "_mm_srli_pi16" || name == "_mm_srai_pi16" || name == "_mm_slli_pi32" ||
      name == "_mm_srli_pi32" || name == "_mm_srai_pi32" || name == "_mm_slli_si64" || name == "_mm_srli_si64")
  {
    need(2);
    std::string kind = name.substr(4, 4) == "slli" ? "pslli" : name.substr(4, 4) == "srli" ? "psrli" : "psrai";
    std::string w = ll(wide(lanes));
    std::string i = sseIntrinsic("llvm.x86.sse2." + kind + (lanes == v4i16 ? ".w" : lanes == v2i32 ? ".d" : ".q"), w, w + ", i32");
    std::string x = widen(lanes, arg(0, lanes), "zeroinitializer"), count = sseScalar(c->args[1], types.intType(32), c);
    return result(narrow(lanes, sseCall(i, w, w + " " + x + ", i32 " + count)), lanes);
  }

  // --- unpacks, packs (the first operand's lanes in the low half) and compares ---
  if (name == "_mm_unpacklo_pi8" || name == "_mm_unpackhi_pi8" || name == "_mm_unpacklo_pi16" ||
      name == "_mm_unpackhi_pi16" || name == "_mm_unpacklo_pi32" || name == "_mm_unpackhi_pi32")
  {
    need(2);
    std::string a = arg(0, lanes), b = arg(1, lanes), r = newTemp();
    uint32_t n = lanes->count, from = name.starts_with("_mm_unpackhi") ? n / 2 : 0;
    std::string mask = "<" + std::to_string(n) + " x i32> <";
    for (uint32_t i = 0; i < n / 2; ++i)
      append(mask, (i ? ", i32 " : "i32 "), decimal(from + i), ", i32 ", decimal(n + from + i));
    append(fn, "  ", r, " = shufflevector ", ll(lanes), " ", a, ", ", ll(lanes), " ", b, ", ", mask, ">\n");
    return result(r, lanes);
  }
  if (name == "_mm_packs_pi16" || name == "_mm_packs_pu16" || name == "_mm_packs_pi32")
  {
    need(2);
    std::string a = arg(0, lanes), b = arg(1, lanes);
    std::string both = widen(lanes, a, b), w = ll(wide(lanes));
    const Ty* half = lanes == v4i16 ? v8i8 : v4i16;
    std::string intrinsic = name == "_mm_packs_pi16"   ? "llvm.x86.sse2.packsswb.128"
                            : name == "_mm_packs_pu16" ? "llvm.x86.sse2.packuswb.128"
                                                       : "llvm.x86.sse2.packssdw.128";
    std::string i = sseIntrinsic(intrinsic, ll(wide(half)), w + ", " + w);
    return result(narrow(half, sseCall(i, ll(wide(half)), w + " " + both + ", " + w + " " + both)), half);
  }
  if (name == "_mm_cmpeq_pi8" || name == "_mm_cmpeq_pi16" || name == "_mm_cmpeq_pi32" || name == "_mm_cmpgt_pi8" ||
      name == "_mm_cmpgt_pi16" || name == "_mm_cmpgt_pi32")
  {
    need(2);
    std::string a = arg(0, lanes), b = arg(1, lanes), compared = newTemp(), r = newTemp();
    std::string predicate = name.starts_with("_mm_cmpeq") ? "eq " : "sgt ";
    append(fn, "  ", compared, " = icmp ", predicate, ll(lanes), " ", a, ", ", b, "\n");
    append(fn, "  ", r, " = sext <", decimal(lanes->count), " x i1> ", compared, " to ", ll(lanes), "\n");
    return result(r, lanes);
  }
  if (name == "_mm_empty")
  {
    // (kpp's code leaves nothing in MMX's registers; a C library's may, as clang 19 builds it: its emms, as clang's)
    // MMX's one instruction kpp emits: its function is compiled for MMX, as clang's _mm_empty is (`__target__("mmx")`).
    // A ThinLTO link compiles a function that names no instruction sets for LLVM's generic CPU, which has no MMX, where
    // the compile's is x86-64's: Windows' release build (lld-link) stopped with "Cannot select: intrinsic
    // %llvm.x86.mmx.emms" (#168's CI), Linux's, whose link the clang driver gives x86-64, did not.
    sseExtension("mmx");
    std::string i = sseIntrinsic("llvm.x86.mmx.emms", "void", "");
    append(fn, "  call void ", i, "()\n");
    return Value{"", types.voidType(), false};
  }
  return std::nullopt;
}

auto codegen::Emitter::avx(const std::string& name, CallExpr* c) -> std::optional<Value>
{
  const Ty* v8i32 = types.vectorType(types.intType(32), 8); // kpp's __m256i (GlobalScopeImpl's builtin)
  const Ty* v4i64 = types.vectorType(types.intType(64), 4);
  const Ty* v16i16 = types.vectorType(types.intType(16), 16);
  const Ty* v32i8 = types.vectorType(types.intType(8), 32);
  std::string suffix = name.substr(name.rfind('_') + 1);
  const Ty* lanes = suffix == "epi8" || suffix == "epu8" ? v32i8 : suffix == "epi16" || suffix == "epu16" ? v16i16
                  : suffix == "epi32" ? v8i32 : suffix == "epi64" || suffix == "epi64x" ? v4i64 : nullptr;
  auto ll = [&](const Ty* t) { return llType(t, c); };
  auto need = [&](size_t n)
  {
    if (c->args.size() < n)
      unsupported(c, name + " with " + std::to_string(c->args.size()) + " arguments");
  };
  // Argument i, an __m256i, as the lanes vt (a vector of another size, an __m128i's, is clang's error too)
  auto arg = [&](size_t i, const Ty* vt)
  {
    const Ty* given = c->args[i]->ty ? types.unqualified(types.stripRef(c->args[i]->ty)) : nullptr;
    if (given && given->kind == TyKind::Vector && given->inner && given->count * given->inner->bits != 256)
      unsupported(c, name + " given " + types.toString(given, &symbols) + ", which is no __m256i");
    return sseArg(c->args[i], vt, c);
  };
  auto result = [&](const std::string& r, const Ty* vt) // an __m256i: the lanes vt bitcast back
  {
    if (vt == v8i32)
      return sseResult(r, v8i32, c);
    std::string b = newTemp();
    append(fn, "  ", b, " = bitcast ", ll(vt), " ", r, " to ", ll(v8i32), "\n");
    return sseResult(b, v8i32, c);
  };
  auto call2 = [&](const std::string& intrinsic, const Ty* ret, const Ty* in)
  {
    std::string a = arg(0, in), b = arg(1, in);
    std::string i = sseIntrinsic(intrinsic, ll(ret), ll(in) + ", " + ll(in));
    return result(sseCall(i, ll(ret), ll(in) + " " + a + ", " + ll(in) + " " + b), ret);
  };

  // --- AVX's: the set forms (_mm256_set_ the highest lane first), the loads and stores ---
  if (name == "_mm256_setzero_si256")
  {
    requireX86(7, name, c);
    return sseResult("zeroinitializer", v8i32, c);
  }
  if ((name.starts_with("_mm256_set1_ep") || name.starts_with("_mm256_set_ep") || name.starts_with("_mm256_setr_ep")) && lanes &&
      suffix != "epu8" && suffix != "epu16" && (suffix == "epi64x") == (lanes == v4i64))
  {
    bool one = name.starts_with("_mm256_set1_"), reversed = name.starts_with("_mm256_set_");
    need(one ? 1 : lanes->count);
    requireX86(7, name, c);
    std::string v = "undef";
    for (uint32_t i = 0; i < (one ? 1 : lanes->count); ++i)
    {
      std::string s = sseScalar(c->args[reversed ? lanes->count - 1 - i : i], lanes->inner, c), next = newTemp();
      append(fn, "  ", next, " = insertelement ", ll(lanes), " ", v, ", ", ll(lanes->inner), " ", s, ", i32 ",
            decimal(i), "\n");
      v = next;
    }
    if (one)
    {
      std::string all = newTemp();
      append(fn, "  ", all, " = shufflevector ", ll(lanes), " ", v, ", ", ll(lanes), " undef, <",
            decimal(lanes->count), " x i32> zeroinitializer\n");
      v = all;
    }
    return result(v, lanes);
  }
  if (name == "_mm256_load_si256" || name == "_mm256_loadu_si256")
  {
    need(1);
    requireX86(7, name, c);
    std::string p = rvalue(c->args[0]).text, r = newTemp();
    append(fn, "  ", r, " = load ", ll(v8i32), ", ptr ", p, (name == "_mm256_load_si256" ? ", align 32\n" : ", align 1\n"));
    return sseResult(r, v8i32, c);
  }
  if (name == "_mm256_store_si256" || name == "_mm256_storeu_si256")
  {
    need(2);
    requireX86(7, name, c);
    std::string p = rvalue(c->args[0]).text, v = arg(1, v8i32);
    append(fn, "  store ", ll(v8i32), " ", v, ", ptr ", p, (name == "_mm256_store_si256" ? ", align 32\n" : ", align 1\n"));
    return Value{"", types.voidType(), false};
  }

  if (name == "_mm256_lddqu_si256")
  {
    // The load at any address by its own instruction, as _mm_lddqu_si128
    need(1);
    requireX86(7, name, c);
    std::string p = rvalue(c->args[0]).text;
    return result(sseCall(sseIntrinsic("llvm.x86.avx.ldu.dq.256", ll(v32i8), "ptr"), ll(v32i8), "ptr " + p), v32i8);
  }
  if (name == "_mm256_stream_si256" || name == "_mm256_stream_load_si256")
  {
    // The store and AVX2's load past the caches, at an address aligned to 32
    bool loads = name == "_mm256_stream_load_si256";
    need(loads ? 1 : 2);
    requireX86(loads ? 8 : 7, name, c);
    std::string p = rvalue(c->args[0]).text, v = loads ? newTemp() : arg(1, v8i32);
    if (loads)
    {
      append(fn, "  ", v, " = load ", ll(v8i32), ", ptr ", p, ", align 32, !nontemporal !{i32 1}\n");
      return sseResult(v, v8i32, c);
    }
    append(fn, "  store ", ll(v8i32), " ", v, ", ptr ", p, ", align 32, !nontemporal !{i32 1}\n");
    return Value{"", types.voidType(), false};
  }
  if (name == "_mm256_zeroupper" || name == "_mm256_zeroall")
  {
    // The registers' upper halves, or the whole of them, made zero: before SSE code, which they would slow down
    requireX86(7, name, c);
    append(fn, "  call void ", sseIntrinsic(name == "_mm256_zeroall" ? "llvm.x86.avx.vzeroall" : "llvm.x86.avx.vzeroupper", "void", ""), "()\n");
    return Value{"", types.voidType(), false};
  }

  // --- AVX2's: the bitwise ones, sums and differences of lanes, products, packs, the byte shuffle and the unpacks, each
  //     within its 128-bit halves as the instructions are ---
  if (name == "_mm256_and_si256" || name == "_mm256_or_si256" || name == "_mm256_xor_si256" || name == "_mm256_andnot_si256")
  {
    need(2);
    requireX86(8, name, c);
    std::string a = arg(0, v8i32), b = arg(1, v8i32);
    if (name == "_mm256_andnot_si256")
      a = sseBinOp("xor", ll(v8i32), a, "<i32 -1, i32 -1, i32 -1, i32 -1, i32 -1, i32 -1, i32 -1, i32 -1>");
    std::string op = name == "_mm256_or_si256" ? "or" : name == "_mm256_xor_si256" ? "xor" : "and";
    return sseResult(sseBinOp(op, ll(v8i32), a, b), v8i32, c);
  }
  if ((name.starts_with("_mm256_add_epi") || name.starts_with("_mm256_sub_epi")) && lanes && suffix != "epi64x")
  {
    need(2);
    requireX86(8, name, c);
    std::string a = arg(0, lanes), b = arg(1, lanes);
    return result(sseBinOp(name.starts_with("_mm256_add") ? "add" : "sub", ll(lanes), a, b), lanes);
  }
  if (name == "_mm256_mulhi_epi16" || name == "_mm256_mulhi_epu16")
  {
    need(2);
    requireX86(8, name, c);
    return call2(name == "_mm256_mulhi_epi16" ? "llvm.x86.avx2.pmulh.w" : "llvm.x86.avx2.pmulhu.w", v16i16, v16i16);
  }
  if (name == "_mm256_maddubs_epi16")
  {
    need(2);
    requireX86(8, name, c);
    return call2("llvm.x86.avx2.pmadd.ub.sw", v16i16, v32i8);
  }
  if (name == "_mm256_packus_epi16" || name == "_mm256_packs_epi16")
  {
    need(2);
    requireX86(8, name, c);
    return call2(name == "_mm256_packs_epi16" ? "llvm.x86.avx2.packsswb" : "llvm.x86.avx2.packuswb", v32i8, v16i16);
  }
  if (name == "_mm256_shuffle_epi8")
  {
    need(2);
    requireX86(8, name, c);
    return call2("llvm.x86.avx2.pshuf.b", v32i8, v32i8);
  }
  if ((name == "_mm256_unpacklo_epi8" || name == "_mm256_unpackhi_epi8" || name == "_mm256_unpacklo_epi16" ||
       name == "_mm256_unpackhi_epi16"))
  {
    need(2);
    requireX86(8, name, c);
    // the low (or high) lanes of each 128-bit half of the two operands interleaved, as clang's shuffle
    uint32_t n = lanes->count, half = n / 2, from = name.starts_with("_mm256_unpackhi") ? half / 2 : 0;
    std::string mask;
    for (uint32_t h = 0; h < 2; ++h)
      for (uint32_t i = 0; i < half / 2; ++i)
        append(mask, (mask.empty() ? "i32 " : ", i32 "), decimal(h * half + from + i), ", i32 ",
                decimal(n + h * half + from + i));
    std::string a = arg(0, lanes), b = arg(1, lanes), r = newTemp();
    append(fn, "  ", r, " = shufflevector ", ll(lanes), " ", a, ", ", ll(lanes), " ", b, ", <", decimal(n),
          " x i32> <", mask, ">\n");
    return result(r, lanes);
  }
  unsupported(c, "the AVX operation " + name);
}

auto codegen::Emitter::msvcBuiltin(NameExpr* n, CallExpr* c) -> std::optional<Value>
{
  if (n->name.parts.size() != 1)
    return std::nullopt;
  std::string name = sym(n->name.parts[0].symbol);
  auto bitsOf = [&](std::initializer_list<std::pair<const char*, int>> names) {
    for (auto [known, bits] : names)
      if (name == known)
        return bits;
    return 0;
  };
  if (int bits = bitsOf({{"_byteswap_ushort", 16}, {"_byteswap_ulong", 32}, {"_byteswap_uint64", 64}, {"__popcnt16", 16}, {"__popcnt", 32}, {"__popcnt64", 64}}))
  {
    if (c->args.size() != 1)
      unsupported(c, name + " with " + std::to_string(c->args.size()) + " arguments");
    std::string iN = "i" + std::to_string(bits), op = name.starts_with("_byteswap") ? "llvm.bswap." + iN : "llvm.ctpop." + iN;
    std::string v = convert(rvalue(c->args[0]), types.intType(bits, true), c).text;
    return Value{sseCall(sseIntrinsic(op, iN, iN), iN, iN + " " + v), types.intType(bits, true)};
  }
  if (int bits = bitsOf({{"_rotl", 32}, {"_rotr", 32}, {"_lrotl", 32}, {"_lrotr", 32}, {"_rotl64", 64}, {"_rotr64", 64}, {"_rotl8", 8}, {"_rotr8", 8}, {"_rotl16", 16}, {"_rotr16", 16}}))
  {
    // The value rotated by the count modulo its width (the instruction's masking): a funnel
    // shift of the value with itself. The count is an int (sign-extended: -1 rotates the other
    // way), for the 8- and 16-bit forms an unsigned char.
    if (c->args.size() != 2)
      unsupported(c, name + " with " + std::to_string(c->args.size()) + " arguments");
    std::string iN = "i" + std::to_string(bits), op = std::string(name.find("rotl") != std::string::npos ? "llvm.fshl." : "llvm.fshr.") + iN;
    bool small = bits < 32;
    std::string v = convert(rvalue(c->args[0]), types.intType(bits, true), c).text;
    std::string count = convert(rvalue(c->args[1]), small ? types.intType(8, true) : types.intType(32), c).text;
    if (bits == 64 || bits == 16)
    {
      std::string wide = newTemp();
      append(fn, "  ", wide, " = ", (bits == 64 ? "sext i32 " : "zext i8 "), count, " to ", iN, "\n");
      count = wide;
    }
    return Value{sseCall(sseIntrinsic(op, iN, iN + ", " + iN + ", " + iN), iN, iN + " " + v + ", " + iN + " " + v + ", " + iN + " " + count),
                 types.intType(bits, true)};
  }
  if (name == "_alloca" || name == "alloca")
  {
    // Stack memory for the rest of the function (StackWalker's buffers): an alloca where the
    // call is, aligned as malloc's (MSVC's _alloca gives 16).
    if (c->args.size() != 1)
      unsupported(c, name + " with " + std::to_string(c->args.size()) + " arguments");
    std::string size = convert(rvalue(c->args[0]), types.intType(64, true), c).text, r = newTemp();
    append(fn, "  ", r, " = alloca i8, i64 ", size, ", align 16\n");
    return Value{r, types.pointer(types.voidType()), false};
  }
  if (name == "_BitScanReverse" || name == "_BitScanForward" || name == "_BitScanReverse64" || name == "_BitScanForward64")
  {
    if (c->args.size() != 2)
      unsupported(c, name + " with " + std::to_string(c->args.size()) + " arguments");
    bool wide = name.ends_with("64"), reverse = name.starts_with("_BitScanReverse");
    std::string iN = wide ? "i64" : "i32";
    std::string index = convert(rvalue(c->args[0]), types.pointer(types.longType(true)), c).text; // (an unsigned long*)
    std::string mask = convert(rvalue(c->args[1]), types.intType(wide ? 64 : 32, true), c).text;
    std::string count = reverse ? "llvm.ctlz." + iN : "llvm.cttz." + iN;
    if (declaredNames.claim("@" + count))
      append(decls, "declare ", iN, " @", count, "(", iN, ", i1)\n");
    std::string zero = newTemp(), bits = newTemp(), at = newTemp(), at32 = newTemp(), found = newTemp(), r = newTemp();
    append(fn, "  ", zero, " = icmp eq ", iN, " ", mask, ", 0\n");
    append(fn, "  ", bits, " = call ", iN, " @", count, "(", iN, " ", mask, ", i1 false)\n");
    if (reverse)
      append(fn, "  ", at, " = sub ", iN, " ", (wide ? "63" : "31"), ", ", bits, "\n");
    else
      append(fn, "  ", at, " = add ", iN, " ", bits, ", 0\n");
    append(fn, "  ", at32, " = ", (wide ? "trunc i64 " : "add i32 "), at, (wide ? " to i32\n" : ", 0\n"));
    // With mask 0 *index is left as it was (MSVC calls it undefined; the instruction leaves it).
    std::string old = newTemp(), kept = newTemp();
    append(fn, "  ", old, " = load i32, ptr ", index, "\n");
    append(fn, "  ", kept, " = select i1 ", zero, ", i32 ", old, ", i32 ", at32, "\n");
    append(fn, "  store i32 ", kept, ", ptr ", index, "\n");
    append(fn, "  ", found, " = xor i1 ", zero, ", true\n");
    append(fn, "  ", r, " = zext i1 ", found, " to i8\n");
    return Value{r, types.intType(8, true)};
  }
  // (a result as the function's declaration types it, where a header declares it)
  auto declared = [&](Value v) {
    auto* f = n->resolved && n->resolved->kind == NodeKind::FunctionDecl ? static_cast<FunctionDecl*>(n->resolved) : nullptr;
    return f ? convert(v, declType(f)->inner, c) : v;
  };
  if (name == "_umul128" || name == "_mul128" || name == "__umulh" || name == "__mulh")
  {
    // The 128-bit product of two 64-bit integers, unsigned (_umul128, __umulh) or signed (_mul128, __mulh), as MSVC
    // and clang-cl emit it, one mul: _umul128 and _mul128 store its high half through their third argument and give
    // its low half, __umulh and __mulh give its high half. They were calls of functions no library has (MSVC has them
    // as intrinsics only), a link error; MinGW-w64's _umul128 is a union with an __int128, which the import does not read.
    bool full = name.ends_with("mul128"), isSigned = name == "_mul128" || name == "__mulh";
    if (c->args.size() != (full ? 3u : 2u))
      unsupported(c, name + " with " + std::to_string(c->args.size()) + " arguments");
    const Ty* i64 = types.intType(64, !isSigned);
    std::string a = convert(rvalue(c->args[0]), i64, c).text, b = convert(rvalue(c->args[1]), i64, c).text;
    std::string extend = isSigned ? "sext" : "zext", wa = newTemp(), wb = newTemp(), product = newTemp();
    std::string shifted = newTemp(), high = newTemp();
    append(fn, "  ", wa, " = ", extend, " i64 ", a, " to i128\n");
    append(fn, "  ", wb, " = ", extend, " i64 ", b, " to i128\n");
    append(fn, "  ", product, " = mul ", (isSigned ? "nsw" : "nuw"), " i128 ", wa, ", ", wb, "\n");
    append(fn, "  ", shifted, " = ", (isSigned ? "ashr" : "lshr"), " i128 ", product, ", 64\n");
    append(fn, "  ", high, " = trunc i128 ", shifted, " to i64\n");
    if (!full)
      return declared(Value{high, i64});
    std::string place = convert(rvalue(c->args[2]), types.pointer(types.voidType()), c, true).text, low = newTemp();
    append(fn, "  store i64 ", high, ", ptr ", place, "\n");
    append(fn, "  ", low, " = trunc i128 ", product, " to i64\n");
    return declared(Value{low, i64});
  }
  if ((name.starts_with("__readgs") || name.starts_with("__readfs")) && sh.target.arm64())
    unsupported(c, name + " (x86's segment registers) for " + sh.target.triple);
  if (int bits = bitsOf({{"__readgsbyte", 8}, {"__readgsword", 16}, {"__readgsdword", 32}, {"__readgsqword", 64},
                         {"__readfsbyte", 8}, {"__readfsword", 16}, {"__readfsdword", 32}, {"__readfsqword", 64}}))
  {
    // The integer at the offset given in the GS or FS segment (on x86-64 Windows GS is the thread's TEB: winnt.h's
    // NtCurrentTeb reads its Self, GS:[0x30]), as clang-cl emits it: a volatile load through address space 256 (GS) or
    // 257 (FS). It was a call of a function no library has (MSVC has them as intrinsics only), a link error.
    if (c->args.size() != 1)
      unsupported(c, name + " with " + std::to_string(c->args.size()) + " arguments");
    std::string space = name[6] == 'g' ? "256" : "257", iN = "i" + std::to_string(bits);
    std::string offset = convert(rvalue(c->args[0]), types.intType(32, true), c).text, wide = newTemp(), at = newTemp();
    std::string r = newTemp();
    append(fn, "  ", wide, " = zext i32 ", offset, " to i64\n");
    append(fn, "  ", at, " = inttoptr i64 ", wide, " to ptr addrspace(", space, ")\n");
    append(fn, "  ", r, " = load volatile ", iN, ", ptr addrspace(", space, ") ", at, ", align ", decimal(bits / 8), "\n");
    return declared(Value{r, types.intType(bits, true)});
  }
  if (name == "_InterlockedCompareExchange128")
  {
    // The 16 bytes at the destination (aligned to 16) replaced by ExchangeHigh:ExchangeLow when they hold the
    // comparand, as MSVC and clang-cl emit it: one cmpxchg16b, sequentially consistent (x86-64's CX16, which 64-bit
    // Windows requires: the function is compiled with it, as clang-cl compiles the intrinsic); what they held is
    // written to the comparand either way, and the result is 1 when they were replaced. It was a call of a function no
    // library has (MSVC has it as an intrinsic only), a link error.
    if (c->args.size() != 4)
      unsupported(c, name + " with " + std::to_string(c->args.size()) + " arguments");
    if (!sh.target.arm64())
      sseExtension("cx16");
    const Ty* i64 = types.intType(64);
    std::string place = convert(rvalue(c->args[0]), types.pointer(types.voidType()), c, true).text;
    std::string high = convert(rvalue(c->args[1]), i64, c).text, low = convert(rvalue(c->args[2]), i64, c).text;
    std::string comparand = convert(rvalue(c->args[3]), types.pointer(types.voidType()), c, true).text;
    std::string wideHigh = newTemp(), shifted = newTemp(), wideLow = newTemp(), exchange = newTemp(), expected = newTemp();
    std::string pair = newTemp(), held = newTemp(), replaced = newTemp(), r = newTemp();
    append(fn, "  ", wideHigh, " = zext i64 ", high, " to i128\n");
    append(fn, "  ", shifted, " = shl i128 ", wideHigh, ", 64\n");
    append(fn, "  ", wideLow, " = zext i64 ", low, " to i128\n");
    append(fn, "  ", exchange, " = or i128 ", shifted, ", ", wideLow, "\n");
    append(fn, "  ", expected, " = load i128, ptr ", comparand, ", align 8\n");
    append(fn, "  ", pair, " = cmpxchg ptr ", place, ", i128 ", expected, ", i128 ", exchange, " seq_cst seq_cst, align 16\n");
    append(fn, "  ", held, " = extractvalue { i128, i1 } ", pair, ", 0\n");
    append(fn, "  store i128 ", held, ", ptr ", comparand, ", align 8\n");
    append(fn, "  ", replaced, " = extractvalue { i128, i1 } ", pair, ", 1\n");
    append(fn, "  ", r, " = zext i1 ", replaced, " to i8\n");
    return declared(Value{r, types.intType(8, true)});
  }
  if ((name == "__rdtsc" || name == "__rdtscp" || name == "_xgetbv") && sh.target.arm64())
    unsupported(c, name + " (an x86 instruction) for " + sh.target.triple);
  if (name == "__rdtsc")
  {
    // The processor's time-stamp counter, as MSVC and clang-cl emit it: rdtsc (llvm.x86.rdtsc). It was a call of a
    // function no library has (MSVC has it as an intrinsic only), a link error.
    if (!c->args.empty())
      unsupported(c, name + " with " + std::to_string(c->args.size()) + " arguments");
    return declared(Value{sseCall(sseIntrinsic("llvm.x86.rdtsc", "i64", ""), "i64", ""), types.intType(64, true)});
  }
  if (name == "__rdtscp")
  {
    // The counter once the instructions before it are done, and which processor it is of (the system's number, IA32_TSC_AUX),
    // which it writes to its argument: rdtscp (llvm.x86.rdtscp), Cycles' time_fast_tick. Clang's ia32intrin.h has it as a
    // function that calls its builtin: until 2026-12-22 "a call that did not resolve yet" in it.
    if (c->args.size() != 1)
      unsupported(c, name + " with " + std::to_string(c->args.size()) + " arguments");
    std::string to = rvalue(c->args[0]).text, both = sseCall(sseIntrinsic("llvm.x86.rdtscp", "{ i64, i32 }", ""), "{ i64, i32 }", "");
    std::string ticks = newTemp(), processor = newTemp();
    append(fn, "  ", ticks, " = extractvalue { i64, i32 } ", both, ", 0\n");
    append(fn, "  ", processor, " = extractvalue { i64, i32 } ", both, ", 1\n");
    append(fn, "  store i32 ", processor, ", ptr ", to, ", align 4\n");
    return declared(Value{ticks, types.intType(64, true)});
  }
  if (name == "_xgetbv")
  {
    // The extended control register its argument names (0: XCR0, the processor state the system saves, AVX's in bit
    // 2), as MSVC and clang-cl emit it: xgetbv (llvm.x86.xgetbv; the function is compiled with XSAVE, as clang's
    // __builtin_ia32_xgetbv needs). It was a call of a function no library has, a link error.
    if (c->args.size() != 1)
      unsupported(c, name + " with " + std::to_string(c->args.size()) + " arguments");
    sseExtension("xsave");
    std::string index = convert(rvalue(c->args[0]), types.intType(32, true), c).text;
    return declared(Value{sseCall(sseIntrinsic("llvm.x86.xgetbv", "i64", "i32"), "i64", "i32 " + index), types.intType(64, true)});
  }
  if (name.starts_with("_Interlocked"))
  {
    // MSVC's interlocked operations (Unreal's WindowsPlatformAtomics), each one instruction, sequentially consistent as
    // MSVC's full-barrier forms are: an operation, then its width (8, 16, 64, Pointer, none for long's 32 bits). They
    // were calls of functions no library has (MSVC has them as intrinsics only), a link error.
    std::string rest = name.substr(12), width;
    for (const char* w : {"Pointer", "64", "16", "8"})
      if (rest.ends_with(w))
      {
        width = w;
        rest = rest.substr(0, rest.size() - width.size());
        break;
      }
    static const std::map<std::string, std::pair<std::string, size_t>> operations = {
      {"ExchangeAdd", {"add", 2}}, {"Exchange", {"xchg", 2}}, {"And", {"and", 2}},       {"Or", {"or", 2}},
      {"Xor", {"xor", 2}},         {"Increment", {"add", 1}}, {"Decrement", {"sub", 1}}, {"CompareExchange", {"cmpxchg", 3}}};
    auto op = operations.find(rest);
    auto* f = n->resolved && n->resolved->kind == NodeKind::FunctionDecl ? static_cast<FunctionDecl*>(n->resolved) : nullptr;
    bool pointer = width == "Pointer";
    if (op == operations.end() || !f || (pointer && rest != "Exchange" && rest != "CompareExchange"))
      return std::nullopt;
    if (c->args.size() != op->second.second)
      unsupported(c, name + " with " + std::to_string(c->args.size()) + " arguments");
    int bits = pointer ? 64 : width.empty() ? (sh.target.windows() ? 32 : 64) : std::stoi(width); // (none: long)
    const Ty* valueTy = pointer ? types.pointer(types.voidType()) : types.intType(bits);
    std::string ty = pointer ? "ptr" : "i" + std::to_string(bits), align = std::to_string(bits / 8);
    std::string place = convert(rvalue(c->args[0]), types.pointer(types.voidType()), c, true).text; // (the place, whatever its type)
    auto arg = [&](size_t i) { return convert(rvalue(c->args[i]), valueTy, c).text; };
    std::string r = newTemp();
    if (rest == "CompareExchange")
    {
      // (destination, exchange, comparand): the value it held
      std::string exchange = arg(1), comparand = arg(2), pair = newTemp();
      append(fn, "  ", pair, " = cmpxchg ptr ", place, ", ", ty, " ", comparand, ", ", ty, " ", exchange, " seq_cst seq_cst, align ", align, "\n");
      append(fn, "  ", r, " = extractvalue { ", ty, ", i1 } ", pair, ", 0\n");
    }
    else if (op->second.second == 1)
    {
      // Increment and Decrement give the new value
      std::string old = newTemp();
      append(fn, "  ", old, " = atomicrmw ", op->second.first, " ptr ", place, ", ", ty, " 1 seq_cst, align ", align, "\n");
      append(fn, "  ", r, " = ", op->second.first, " ", ty, " ", old, ", 1\n");
    }
    else
      append(fn, "  ", r, " = atomicrmw ", op->second.first, " ptr ", place, ", ", ty, " ", arg(1), " seq_cst, align ", align, "\n");
    return convert(Value{r, valueTy}, declType(f)->inner, c);
  }
  if (name == "_ReadWriteBarrier")
  {
    // No reordering of memory accesses across it by the compiler (no instruction): a fence within the thread.
    if (!c->args.empty())
      unsupported(c, name + " with " + std::to_string(c->args.size()) + " arguments");
    fn += "  fence syncscope(\"singlethread\") seq_cst\n";
    return Value{"", types.voidType(), false};
  }
  if (name == "__faststorefence")
  {
    // x64's full fence (MSVC's winnt.h: `#define MemoryBarrier __faststorefence`, and FastFence of it, as MinGW-w64's
    // winnt.h has): no load or store crosses it, in this thread or as other threads see them, as clang gives it.
    if (!c->args.empty())
      unsupported(c, name + " with " + std::to_string(c->args.size()) + " arguments");
    fn += "  fence seq_cst\n";
    return Value{"", types.voidType(), false};
  }
  if (name == "__debugbreak")
  {
    // A breakpoint where the call is (int3 on x86-64, brk on arm64), as MSVC and clang-cl emit it: llvm.debugtrap.
    if (!c->args.empty())
      unsupported(c, name + " with " + std::to_string(c->args.size()) + " arguments");
    if (declaredNames.claim("@llvm.debugtrap"))
      decls += "declare void @llvm.debugtrap()\n";
    fn += "  call void @llvm.debugtrap()\n";
    return Value{"", types.voidType(), false};
  }
  if (name == "_ReturnAddress")
  {
    // The address the function the call is in returns to, as MSVC and clang-cl give it: llvm.returnaddress of its own
    // frame (0). (A function inlined into another gives that one's, as with them.)
    if (!c->args.empty())
      unsupported(c, name + " with " + std::to_string(c->args.size()) + " arguments");
    if (declaredNames.claim("@llvm.returnaddress"))
      decls += "declare ptr @llvm.returnaddress(i32 immarg)\n";
    std::string r = newTemp();
    append(fn, "  ", r, " = call ptr @llvm.returnaddress(i32 0)\n");
    return Value{r, types.pointer(types.voidType()), false};
  }
  if ((name == "__cpuid" || name == "__cpuidex") && sh.target.arm64())
    unsupported(c, name + " (x86's cpuid instruction) for " + sh.target.triple);
  if (name == "__cpuid" || name == "__cpuidex")
  {
    if (c->args.size() != (name == "__cpuid" ? 2u : 3u))
      unsupported(c, name + " with " + std::to_string(c->args.size()) + " arguments");
    std::string info = convert(rvalue(c->args[0]), types.pointer(types.intType(32)), c).text;
    std::string leaf = convert(rvalue(c->args[1]), types.intType(32), c).text;
    std::string sub = name == "__cpuidex" ? convert(rvalue(c->args[2]), types.intType(32), c).text : "0";
    std::string regs = newTemp();
    append(fn, "  ", regs, " = call { i32, i32, i32, i32 } asm sideeffect \"cpuid\", \"={ax},={bx},={cx},={dx},{ax},{cx},~{dirflag},~{fpsr},~{flags}\"(i32 ",
          leaf, ", i32 ", sub, ")\n");
    for (int i = 0; i < 4; ++i)
    {
      std::string v = newTemp(), slot = newTemp();
      append(fn, "  ", v, " = extractvalue { i32, i32, i32, i32 } ", regs, ", ", decimal(i), "\n");
      append(fn, "  ", slot, " = getelementptr inbounds i32, ptr ", info, ", i64 ", decimal(i), "\n");
      append(fn, "  store i32 ", v, ", ptr ", slot, "\n");
    }
    return Value{"", types.voidType(), false};
  }
  return std::nullopt;
}

auto codegen::Emitter::gccBuiltin(NameExpr* n, CallExpr* c) -> std::optional<Value>
{
  if (n->name.parts.size() != 1)
    return std::nullopt;
  std::string name = sym(n->name.parts[0].symbol);
  auto arguments = [&](size_t least, size_t most)
  {
    if (c->args.size() < least || c->args.size() > most)
      unsupported(c, name + " with " + std::to_string(c->args.size()) + " arguments");
  };
  // cpuid.h's __get_cpuid_max, __get_cpuid and __get_cpuid_count, inline functions whose bodies are
  // inline asm: the cpuid instruction as MSVC's __cpuid is (msvcBuiltin, the subleaf 0 where none is
  // given), without branches. __get_cpuid answers a leaf only when the highest leaf of its range (0
  // or 0x80000000) is at least it; otherwise it gives 0 and the four values stay as they were.
  if ((name == "__get_cpuid_max" || name == "__get_cpuid" || name == "__get_cpuid_count") && sh.target.arm64())
    unsupported(c, name + " (x86's cpuid instruction) for " + sh.target.triple);
  if (name == "__get_cpuid_max" || name == "__get_cpuid" || name == "__get_cpuid_count")
  {
    bool highestOnly = name == "__get_cpuid_max", withSubleaf = name == "__get_cpuid_count";
    size_t count = highestOnly ? 2 : withSubleaf ? 6 : 5;
    arguments(count, count);
    const Ty* u32 = types.intType(32, true);
    auto cpuid = [&](const std::string& leaf, const std::string& subleaf)
    {
      std::string regs = newTemp();
      append(fn, "  ", regs, " = call { i32, i32, i32, i32 } asm sideeffect \"cpuid\", \"={ax},={bx},={cx},={dx},{ax},{cx},~{dirflag},~{fpsr},~{flags}\"(i32 ",
            leaf, ", i32 ", subleaf, ")\n");
      std::vector<std::string> out;
      for (int i = 0; i < 4; ++i)
      {
        out.push_back(newTemp());
        append(fn, "  ", out.back(), " = extractvalue { i32, i32, i32, i32 } ", regs, ", ", decimal(i), "\n");
      }
      return out;
    };
    std::string leaf = convert(rvalue(c->args[0]), u32, c).text;
    if (highestOnly)
    {
      // The highest leaf of the range in eax, and ebx (the vendor's first four letters for leaf 0) in
      // *sig unless sig is null (stored into a slot of its own then).
      std::string sig = convert(rvalue(c->args[1]), types.pointer(u32), c).text;
      std::vector<std::string> regs = cpuid(leaf, "0");
      std::string slot = "%v" + std::to_string(temp++), isNull = newTemp(), to = newTemp();
      append(allocas, "  ", slot, " = alloca i32\n");
      append(fn, "  ", isNull, " = icmp eq ptr ", sig, ", null\n");
      append(fn, "  ", to, " = select i1 ", isNull, ", ptr ", slot, ", ptr ", sig, "\n");
      append(fn, "  store i32 ", regs[1], ", ptr ", to, "\n");
      return Value{regs[0], u32};
    }
    std::string subleaf = withSubleaf ? convert(rvalue(c->args[1]), u32, c).text : "0";
    std::vector<std::string> outs;
    for (size_t i = withSubleaf ? 2 : 1; i < c->args.size(); ++i)
      outs.push_back(convert(rvalue(c->args[i]), types.pointer(u32), c).text);
    std::string range = newTemp(), none = newTemp(), below = newTemp(), refused = newTemp();
    append(fn, "  ", range, " = and i32 ", leaf, ", -2147483648\n");
    std::vector<std::string> highest = cpuid(range, "0");
    append(fn, "  ", none, " = icmp eq i32 ", highest[0], ", 0\n");
    append(fn, "  ", below, " = icmp ult i32 ", highest[0], ", ", leaf, "\n");
    append(fn, "  ", refused, " = or i1 ", none, ", ", below, "\n");
    std::vector<std::string> regs = cpuid(leaf, subleaf);
    for (int i = 0; i < 4; ++i)
    {
      std::string old = newTemp(), kept = newTemp();
      append(fn, "  ", old, " = load i32, ptr ", outs[size_t(i)], "\n");
      append(fn, "  ", kept, " = select i1 ", refused, ", i32 ", old, ", i32 ", regs[size_t(i)], "\n");
      append(fn, "  store i32 ", kept, ", ptr ", outs[size_t(i)], "\n");
    }
    std::string answered = newTemp(), r = newTemp();
    append(fn, "  ", answered, " = xor i1 ", refused, ", true\n");
    append(fn, "  ", r, " = zext i1 ", answered, " to i32\n");
    return Value{r, types.intType(32)};
  }
  if (!name.starts_with("__builtin_"))
    return std::nullopt;
  std::string base = name.substr(10);
  // clz, ctz and popcount: the operand is an unsigned int, an unsigned long (the target's C long: 32
  // bits on Windows, 64 on LP64 targets) or an unsigned long long by the suffix, the count an int.
  // A zero's clz and ctz are its width (llvm.ctlz and llvm.cttz with is_zero_poison false; GCC
  // leaves them undefined).
  for (const char* prefix : {"clz", "ctz", "popcount"})
  {
    std::string p = prefix;
    if (base.rfind(p, 0) != 0)
      continue;
    std::string suffix = base.substr(p.size());
    const Ty* operand = suffix.empty() ? types.intType(32, true) : suffix == "l" ? types.longType(true) : suffix == "ll" ? types.intType(64, true) : nullptr;
    if (!operand)
      return std::nullopt;
    arguments(1, 1);
    std::string iN = "i" + std::to_string(operand->bits);
    std::string v = convert(rvalue(c->args[0]), operand, c).text;
    std::string op = p == "clz" ? "llvm.ctlz." : p == "ctz" ? "llvm.cttz." : "llvm.ctpop.";
    std::string r = p == "popcount" ? sseCall(sseIntrinsic(op + iN, iN, iN), iN, iN + " " + v)
                                    : sseCall(sseIntrinsic(op + iN, iN, iN + ", i1"), iN, iN + " " + v + ", i1 false");
    if (operand->bits != 32)
    {
      std::string narrow = newTemp();
      append(fn, "  ", narrow, " = trunc ", iN, " ", r, " to i32\n");
      r = narrow;
    }
    return Value{r, types.intType(32)};
  }
  if (base == "ffs" || base == "ffsl" || base == "ffsll")
  {
    // One more than the index of the lowest set bit, 0 for 0, of an int, a long (the target's C long) or a long long by
    // the suffix, the answer an int, as clang emits it: llvm.cttz with a zero poison, plus 1, and a select of 0 for 0.
    arguments(1, 1);
    const Ty* operand = base == "ffs" ? types.intType(32) : base == "ffsl" ? types.longType() : types.intType(64);
    std::string iN = "i" + std::to_string(operand->bits);
    std::string v = convert(rvalue(c->args[0]), operand, c).text;
    std::string trailing = sseCall(sseIntrinsic("llvm.cttz." + iN, iN, iN + ", i1"), iN, iN + " " + v + ", i1 true");
    std::string plus = newTemp(), zero = newTemp(), r = newTemp();
    append(fn, "  ", plus, " = add ", iN, " ", trailing, ", 1\n");
    append(fn, "  ", zero, " = icmp eq ", iN, " ", v, ", 0\n");
    append(fn, "  ", r, " = select i1 ", zero, ", ", iN, " 0, ", iN, " ", plus, "\n");
    if (operand->bits != 32)
    {
      std::string narrow = newTemp();
      append(fn, "  ", narrow, " = trunc ", iN, " ", r, " to i32\n");
      r = narrow;
    }
    return Value{r, types.intType(32)};
  }
  if (base == "return_address" || base == "frame_address")
  {
    // The address the function returns to, or its frame's, of the frame the constant level names (0 its own), as clang
    // emits them: llvm.returnaddress and llvm.frameaddress.
    arguments(1, 1);
    std::optional<int64_t> level = evalConst(c->args[0], 0);
    if (!level || *level < 0)
      unsupported(c, name + " of a level that is no constant");
    std::string intrinsic = base == "return_address" ? "@llvm.returnaddress" : "@llvm.frameaddress.p0";
    if (declaredNames.claim(intrinsic))
      append(decls, "declare ptr ", intrinsic, "(i32 immarg)\n");
    std::string r = newTemp();
    append(fn, "  ", r, " = call ptr ", intrinsic, "(i32 ", decimal(*level), ")\n");
    return Value{r, types.pointer(types.voidType()), false};
  }
  if (base == "trap" || base == "unreachable")
  {
    // An abnormal end of the program where the call is (ud2 on x86-64, brk on arm64), as clang emits __builtin_trap:
    // llvm.trap, which does not return. __builtin_unreachable's too: clang emits LLVM's unreachable there, past which a
    // program that reaches it runs into whatever code comes next (C++ leaves it undefined), and kpp's program ends.
    arguments(0, 0);
    if (declaredNames.claim("@llvm.trap"))
      decls += "declare void @llvm.trap()\n";
    fn += "  call void @llvm.trap()\n";
    return Value{"", types.voidType(), false};
  }
  if (base == "readcyclecounter")
  {
    // The processor's cycle counter (rdtsc on x86-64, cntvct_el0 on arm64), as clang emits it: llvm.readcyclecounter.
    arguments(0, 0);
    if (declaredNames.claim("@llvm.readcyclecounter"))
      decls += "declare i64 @llvm.readcyclecounter()\n";
    std::string r = newTemp();
    append(fn, "  ", r, " = call i64 @llvm.readcyclecounter()\n");
    return Value{r, types.intType(64, true), false};
  }
  if (base == "ia32_tzcnt_u16" || base == "ia32_tzcnt_u32" || base == "ia32_tzcnt_u64")
  {
    // The tzcnt instruction (clang's bmiintrin.h: __tzcnt_u64's body, which Unreal's lz4hc calls as _tzcnt_u64): the
    // trailing zeros, a zero's its width, of the operand's type
    arguments(1, 1);
    int bits = std::stoi(base.substr(12));
    std::string iN = "i" + std::to_string(bits);
    const Ty* operand = types.intType(uint8_t(bits), true);
    std::string v = convert(rvalue(c->args[0]), operand, c).text;
    return Value{sseCall(sseIntrinsic("llvm.cttz." + iN, iN, iN + ", i1"), iN, iN + " " + v + ", i1 false"), operand};
  }
  if (base == "bswap16" || base == "bswap32" || base == "bswap64")
  {
    arguments(1, 1);
    int bits = std::stoi(base.substr(5));
    std::string iN = "i" + std::to_string(bits);
    std::string v = convert(rvalue(c->args[0]), types.intType(uint8_t(bits), true), c).text;
    return Value{sseCall(sseIntrinsic("llvm.bswap." + iN, iN, iN), iN, iN + " " + v), types.intType(uint8_t(bits), true)};
  }
  if (base == "bitreverse8" || base == "bitreverse16" || base == "bitreverse32" || base == "bitreverse64")
  {
    // The operand's bits in reverse order, of its type, as clang emits them (GCC has none): llvm.bitreverse. The 64-bit
    // one's type is the target's uint64_t, as clang declares it (unsigned long on Linux and FreeBSD): its declaration's.
    arguments(1, 1);
    int bits = std::stoi(base.substr(10));
    std::string iN = "i" + std::to_string(bits);
    const Ty* declared = n->resolved ? declType(n->resolved) : nullptr;
    const Ty* operand = declared && declared->kind == TyKind::Function && declared->inner ? declared->inner : types.intType(uint8_t(bits), true);
    std::string v = convert(rvalue(c->args[0]), operand, c).text;
    return Value{sseCall(sseIntrinsic("llvm.bitreverse." + iN, iN, iN), iN, iN + " " + v), operand};
  }
  if (base == "nanf" || base == "nan")
  {
    // A quiet NaN, a float of nanf and a double of nan, of a narrow string literal, as clang folds it (nanBuiltinBits: ""
    // the default one, a number its payload), and for any other argument what the C library's nanf or nan makes of the text,
    // as clang calls it (abseil's MakeNan(const char*); until 2026-12-23 an error).
    arguments(1, 1);
    Expr* argument = c->args[0];
    while (argument->kind == NodeKind::ParenExpr)
      argument = static_cast<ParenExpr*>(argument)->inner;
    int width = base == "nanf" ? 32 : 64;
    std::optional<uint64_t> bits;
    if (argument->kind == NodeKind::LiteralExpr && static_cast<LiteralExpr*>(argument)->literalKind == TokenKind::String)
    {
      auto* l = static_cast<LiteralExpr*>(argument);
      std::string spliced, bytes;
      bool narrow = true;
      const std::vector<Token>& toks = *literalFile(l)->tokens;
      for (size_t i = l->token; i < toks.size() && toks[i].getKind() == TokenKind::String; ++i)
      {
        std::string_view spelling = literalSpelling(l, uint32_t(i), spliced);
        narrow = narrow && (spelling.starts_with("\"") || spelling.starts_with("R\"")) && decodeNarrowString(spelling, bytes);
      }
      if (narrow)
        bits = nanBuiltinBits(bytes, width);
    }
    if (!bits)
    {
      const Ty* declared = n->resolved ? declType(n->resolved) : nullptr;
      const Ty* text = declared && declared->kind == TyKind::Function && declared->args.size() == 1 ? declared->args[0] : nullptr;
      if (!text || text->kind != TyKind::Pointer)
        unsupported(c, name + " without its declaration");
      std::string given = convert(rvalue(c->args[0]), text, c).text, r = newTemp();
      const char* result = width == 32 ? "float" : "double";
      if (declaredNames.claim("@" + base))
        append(decls, "declare ", result, " @", base, "(ptr)\n");
      append(fn, "  ", r, " = call ", result, " @", base, "(ptr ", given, ")\n");
      return Value{r, types.floatType(uint8_t(width))};
    }
    // (LLVM writes a float as the double of its value: a float NaN's significand in the double's top bits)
    uint64_t raw = width == 32 ? (0x7FFull << 52) | (uint64_t(*bits & 0x7FFFFF) << 29) : *bits;
    char text[32];
    snprintf(text, sizeof text, "0x%016llX", (unsigned long long)raw);
    return Value{text, types.floatType(uint8_t(width))};
  }
  if (base == "rotateleft8" || base == "rotateleft16" || base == "rotateleft32" || base == "rotateleft64" || base == "rotateright8" ||
      base == "rotateright16" || base == "rotateright32" || base == "rotateright64")
  {
    // The value rotated by the count modulo its width, both of the operand's type: a funnel shift of
    // the value with itself, as msvcBuiltin's _rotl64 (clang's ia32intrin.h: __rolb ... __rorq, which
    // MinGW-w64's intrin.h names `#define _rotl64 __rolq`).
    arguments(2, 2);
    bool left = base.starts_with("rotateleft");
    int bits = std::stoi(base.substr(left ? 10 : 11));
    std::string iN = "i" + std::to_string(bits);
    const Ty* operand = types.intType(uint8_t(bits), true);
    std::string v = convert(rvalue(c->args[0]), operand, c).text;
    std::string count = convert(rvalue(c->args[1]), operand, c).text;
    std::string op = std::string(left ? "llvm.fshl." : "llvm.fshr.") + iN;
    return Value{sseCall(sseIntrinsic(op, iN, iN + ", " + iN + ", " + iN), iN, iN + " " + v + ", " + iN + " " + v + ", " + iN + " " + count), operand};
  }
  if (base == "constant_p")
  {
    // Whether the argument is a constant, as clang decides it without optimizing: 1 for a constant expression kpp folds
    // (an integer's or a floating value's: literals, constants and the operators on those), else 0, the argument not
    // evaluated. (For another value clang emits llvm.is.constant, which only an optimizer makes 1, where inlining gave
    // the argument a constant value: the code that asks chooses between two ways to the same value.) macOS's
    // libkern/_OSByteOrder.h writes OSSwapInt16(x) as `__builtin_constant_p(x) ? the constant's swap : _OSSwapInt16(x)`,
    // which CoreFoundation's inline CFSwapInt16BigToHost calls (OpenTTD's font_osx.cpp: "a call that did not resolve").
    arguments(1, 1);
    std::optional<ConstValue> v = foldConst(c->args[0]);
    bool constant = v && (v->kind == ConstValue::Kind::Int || v->kind == ConstValue::Kind::Float);
    return Value{constant ? "1" : "0", types.intType(32)};
  }
  if (base == "expect")
  {
    // The first argument's value (the second, a constant, only says which value is likely).
    arguments(2, 2);
    Value v = convert(rvalue(c->args[0]), types.longType(), c);
    rvalue(c->args[1]);
    return Value{v.text, types.longType()};
  }
  if (base == "prefetch")
  {
    // The address, then a read (0) or a write (1) and the locality 0 to 3, both constants (0 and 3
    // when left out), as llvm.prefetch takes them.
    arguments(1, 3);
    auto constant = [&](size_t i, int64_t otherwise) -> int64_t
    {
      if (i >= c->args.size())
        return otherwise;
      std::optional<int64_t> k = evalConst(c->args[i], 0);
      if (!k)
        unsupported(c, name + " with an argument that is no constant");
      return *k;
    };
    int64_t write = constant(1, 0), locality = constant(2, 3);
    std::string address = convert(rvalue(c->args[0]), types.pointer(types.voidType()), c, true).text;
    append(fn, "  call void ", sseIntrinsic("llvm.prefetch.p0", "void", "ptr, i32, i32, i32"), "(ptr ", address, ", i32 ", decimal(write & 1),
          ", i32 ", decimal(locality & 3), ", i32 1)\n");
    return Value{"", types.voidType(), false};
  }
  if (base == "debugtrap")
  {
    // A breakpoint where the call is (int3 on x86-64, brk on arm64), after which the program goes on, as clang emits it
    // and MSVC's __debugbreak (msvcBuiltin): llvm.debugtrap.
    arguments(0, 0);
    if (declaredNames.claim("@llvm.debugtrap"))
      decls += "declare void @llvm.debugtrap()\n";
    fn += "  call void @llvm.debugtrap()\n";
    return Value{"", types.voidType(), false};
  }
  if (base == "memcpy" || base == "memmove" || base == "memset")
  {
    // The C library's functions, as clang emits them: llvm.memcpy, llvm.memmove and llvm.memset (a call of the
    // function, or a few moves of a small constant size), each giving the destination.
    arguments(3, 3);
    const Ty* voidPointer = types.pointer(types.voidType());
    std::string to = convert(rvalue(c->args[0]), voidPointer, c, true).text;
    std::string from = base == "memset" ? convert(rvalue(c->args[1]), types.intType(32), c).text
                                        : convert(rvalue(c->args[1]), voidPointer, c, true).text;
    std::string size = convert(rvalue(c->args[2]), types.intType(64, true), c).text;
    if (base == "memset")
    {
      std::string byte = newTemp();
      append(fn, "  ", byte, " = trunc i32 ", from, " to i8\n");
      std::string set = sseIntrinsic("llvm.memset.p0.i64", "void", "ptr, i8, i64, i1");
      append(fn, "  call void ", set, "(ptr ", to, ", i8 ", byte, ", i64 ", size, ", i1 false)\n");
    }
    else
    {
      std::string copy = sseIntrinsic("llvm." + base + ".p0.p0.i64", "void", "ptr, ptr, i64, i1");
      append(fn, "  call void ", copy, "(ptr ", to, ", ptr ", from, ", i64 ", size, ", i1 false)\n");
    }
    return Value{to, voidPointer, false};
  }
  if (base == "alloca")
  {
    // Stack memory for the rest of the function, as _alloca's (aligned to 16 bytes, as clang's).
    arguments(1, 1);
    std::string size = convert(rvalue(c->args[0]), types.intType(64, true), c).text, r = newTemp();
    append(fn, "  ", r, " = alloca i8, i64 ", size, ", align 16\n");
    return Value{r, types.pointer(types.voidType()), false};
  }
  if (base == "alloca_with_align")
  {
    // The same, aligned to the second argument, in bits: a constant power of two from 8 to 2^30, which clang refuses
    // otherwise (GCC beyond 2^31; Eigen's EIGEN_ALIGNED_ALLOCA, CHAR_BIT * EIGEN_DEFAULT_ALIGN_BYTES), and never less
    // than __builtin_alloca's 16 bytes.
    arguments(2, 2);
    std::optional<int64_t> bits = sseImmediate(c->args[1]);
    if (!bits || *bits < 8 || *bits > (int64_t(1) << 30) || (*bits & (*bits - 1)) != 0)
      fail(c->args[1], "__builtin_alloca_with_align's alignment is " +
                           (bits ? std::to_string(*bits) + " bits" : std::string("no constant")) +
                           ": clang takes a constant power of two from 8 bits to 2^30 (GCC to 2^31)");
    std::string size = convert(rvalue(c->args[0]), types.intType(64, true), c).text, r = newTemp();
    append(fn, "  ", r, " = alloca i8, i64 ", size, ", align ", decimal(std::max<int64_t>(*bits / 8, 16)), "\n");
    return Value{r, types.pointer(types.voidType()), false};
  }
  return std::nullopt;
}

// GCC's atomic builtins (gcc_atomics.hpp) on an integer or a pointer of 1, 2, 4 or 8 bytes, or a bool, each the LLVM
// instruction clang emits for it: cmpxchg, atomicrmw, an atomic load or store, a fence. The __sync_ forms are sequentially
// consistent, but __sync_lock_test_and_set, which acquires, and __sync_lock_release, which releases; the __atomic_
// forms take their memory order (__ATOMIC_RELAXED 0 to __ATOMIC_SEQ_CST 5), one that is no constant as
// __ATOMIC_SEQ_CST, the strongest; an order the operation has none of (a load's release) is an error, where GCC warns.
auto codegen::Emitter::atomicBuiltin(NameExpr* n, CallExpr* c) -> std::optional<Value>
{
  if (n->name.parts.size() != 1 || n->name.parts[0].symbol == UINT32_MAX)
    return std::nullopt;
  std::string name = sym(n->name.parts[0].symbol);
  GccAtomic kind = gccAtomic(name);
  if (kind == GccAtomic::None)
  {
    if (name.starts_with("__sync_") || name.starts_with("__atomic_"))
      unsupported(c, "GCC's atomic builtin " + name);
    return std::nullopt;
  }
  auto arguments = [&](size_t count)
  {
    if (c->args.size() != count)
      unsupported(c, name + " with " + std::to_string(c->args.size()) + " arguments");
  };
  // A memory order, LLVM's name of it (a relaxed one is monotonic). What GCC refuses of an operation is an error: a
  // load's release or acq_rel, a store's acquire, consume or acq_rel, a failed compare-exchange's release or acq_rel.
  auto order = [&](size_t i, std::initializer_list<int64_t> refused) -> std::string
  {
    std::optional<int64_t> k = evalConst(c->args[i], 0);
    if (!k)
    {
      rvalue(c->args[i]);
      return "seq_cst";
    }
    static const char* const names[] = {"monotonic", "acquire", "acquire", "release", "acq_rel", "seq_cst"};
    static const char* const spelled[] = {"RELAXED", "CONSUME", "ACQUIRE", "RELEASE", "ACQ_REL", "SEQ_CST"};
    if (*k < 0 || *k > 5)
      fail(c, name + " with the memory order " + std::to_string(*k) + ", none of __ATOMIC_RELAXED (0) to __ATOMIC_SEQ_CST (5)");
    for (int64_t r : refused)
      if (*k == r)
        fail(c, name + " with the memory order __ATOMIC_" + spelled[*k] + ", which GCC refuses for it");
    return names[*k];
  };
  if (name == "__sync_synchronize" || name == "__atomic_thread_fence" || name == "__atomic_signal_fence")
  {
    bool sync = name == "__sync_synchronize";
    arguments(sync ? 0 : 1);
    std::string o = sync ? "seq_cst" : order(0, {});
    if (o != "monotonic") // (a relaxed fence orders nothing)
      append(fn, std::string("  fence "), (name == "__atomic_signal_fence" ? "syncscope(\"singlethread\") " : ""), o, "\n");
    return Value{"", types.voidType(), false};
  }
  if (name == "__atomic_always_lock_free" || name == "__atomic_is_lock_free")
  {
    // An object of 1, 2, 4 or 8 bytes is, on every target kpp builds for (16 only with cmpxchg16b, which clang does
    // not assume either).
    arguments(2);
    std::optional<int64_t> size = evalConst(c->args[0], 0);
    if (!size)
      unsupported(c, name + " of a size that is no constant");
    rvalue(c->args[1]);
    return Value{*size == 1 || *size == 2 || *size == 4 || *size == 8 ? "true" : "false", types.boolType(), false};
  }
  if (name == "__atomic_test_and_set" || name == "__atomic_clear")
  {
    // The byte the pointer points to, whatever its type: set to 1, whether it was set; or cleared.
    arguments(2);
    std::string place = convert(rvalue(c->args[0]), types.pointer(types.voidType()), c, true).text;
    if (name == "__atomic_clear")
    {
      append(fn, "  store atomic i8 0, ptr ", place, " ", order(1, {1, 2, 4}), ", align 1\n");
      return Value{"", types.voidType(), false};
    }
    std::string old = newTemp(), r = newTemp();
    append(fn, "  ", old, " = atomicrmw xchg ptr ", place, ", i8 1 ", order(1, {}), ", align 1\n");
    append(fn, "  ", r, " = icmp ne i8 ", old, ", 0\n");
    return Value{r, types.boolType(), false};
  }
  // The others act on the object the first argument points to: an integer or a pointer of 1, 2, 4 or 8 bytes, at its
  // own alignment (as GCC asks), or a bool, whose byte is 0 or 1 (glog's `__sync_val_compare_and_swap(&flag, false, true)`;
  // until 2026-12-23 an error).
  if (c->args.empty())
    unsupported(c, name + " without arguments");
  const Ty* place = c->args[0]->ty ? types.unqualified(types.stripRef(c->args[0]->ty)) : nullptr;
  if (!place || place->kind != TyKind::Pointer || !place->inner)
    fail(c, name + " of something that is no pointer");
  const Ty* t = types.unqualified(place->inner);
  bool pointer = t->kind == TyKind::Pointer, truth = t->kind == TyKind::Bool;
  uint64_t size = pointer || truth || t->kind == TyKind::Int || t->kind == TyKind::Char || t->kind == TyKind::Enum ? sizeOf(t, c) : 0;
  if (size != 1 && size != 2 && size != 4 && size != 8)
    unsupported(c, name + " of " + types.toString(t, &symbols) + " (an integer or a pointer of 1, 2, 4 or 8 bytes, or a bool, it builds)");
  std::string ty = truth ? "i8" : llType(t, c), align = ", align " + std::to_string(size);
  std::string at = convert(rvalue(c->args[0]), types.pointer(types.voidType()), c, true).text;
  auto value = [&](size_t i) -> std::string
  {
    std::string v = convert(rvalue(c->args[i]), t, c).text;
    if (!truth)
      return v;
    std::string byte = newTemp();
    append(fn, "  ", byte, " = zext i1 ", v, " to i8\n");
    return byte;
  };
  // What the operation read from the object.
  auto read = [&](const std::string& v) -> Value
  {
    if (!truth)
      return Value{v, t, false};
    std::string r = newTemp();
    append(fn, "  ", r, " = icmp ne i8 ", v, ", 0\n");
    return Value{r, t, false};
  };
  // __sync_fetch_and_add and __atomic_fetch_add give the value before, __sync_add_and_fetch and __atomic_add_fetch the
  // value after (nand: ~(old & v))
  std::string op;
  bool after = false;
  for (const char* o : {"add", "sub", "or", "and", "xor", "nand"})
    for (const std::string& form : {"__sync_fetch_and_" + std::string(o), "__atomic_fetch_" + std::string(o)})
      if (name == form)
        op = o;
  for (const char* o : {"add", "sub", "or", "and", "xor", "nand"})
    for (const std::string& form : {"__sync_" + std::string(o) + "_and_fetch", "__atomic_" + std::string(o) + "_fetch"})
      if (name == form)
        op = o, after = true;
  if (!op.empty())
  {
    if (pointer || truth)
      unsupported(c, name + (pointer ? " of a pointer" : " of a bool"));
    bool sync = name.starts_with("__sync_");
    arguments(sync ? 2 : 3);
    std::string v = value(1), old = newTemp();
    std::string o = sync ? "seq_cst" : order(2, {});
    append(fn, "  ", old, " = atomicrmw ", op, " ptr ", at, ", ", ty, " ", v, " ", o, align, "\n");
    if (!after)
      return Value{old, t, false};
    std::string r = newTemp();
    if (op == "nand")
    {
      std::string both = newTemp();
      append(fn, "  ", both, " = and ", ty, " ", old, ", ", v, "\n");
      append(fn, "  ", r, " = xor ", ty, " ", both, ", -1\n");
    }
    else
      append(fn, "  ", r, " = ", op, " ", ty, " ", old, ", ", v, "\n");
    return Value{r, t, false};
  }
  if (name == "__sync_bool_compare_and_swap" || name == "__sync_val_compare_and_swap")
  {
    arguments(3);
    std::string expected = value(1), desired = value(2), pair = newTemp(), r = newTemp();
    append(fn, "  ", pair, " = cmpxchg ptr ", at, ", ", ty, " ", expected, ", ", ty, " ", desired, " seq_cst seq_cst",
          align, "\n");
    bool success = name == "__sync_bool_compare_and_swap";
    append(fn, "  ", r, " = extractvalue { ", ty, ", i1 } ", pair, (success ? ", 1\n" : ", 0\n"));
    return success ? Value{r, types.boolType(), false} : read(r);
  }
  if (name == "__sync_lock_test_and_set" || name == "__atomic_exchange_n")
  {
    bool sync = name == "__sync_lock_test_and_set";
    arguments(sync ? 2 : 3);
    std::string v = value(1), r = newTemp();
    append(fn, "  ", r, " = atomicrmw xchg ptr ", at, ", ", ty, " ", v, " ", (sync ? "acquire" : order(2, {})), align, "\n");
    return read(r);
  }
  if (name == "__sync_lock_release")
  {
    arguments(1);
    append(fn, "  store atomic ", ty, " ", (pointer ? "null" : "0"), ", ptr ", at, " release", align, "\n");
    return Value{"", types.voidType(), false};
  }
  if (name == "__atomic_load_n")
  {
    arguments(2);
    std::string r = newTemp();
    append(fn, "  ", r, " = load atomic ", ty, ", ptr ", at, " ", order(1, {3, 4}), align, "\n");
    return read(r);
  }
  if (name == "__atomic_store_n")
  {
    arguments(3);
    std::string v = value(1);
    append(fn, "  store atomic ", ty, " ", v, ", ptr ", at, " ", order(2, {1, 2, 4}), align, "\n");
    return Value{"", types.voidType(), false};
  }
  // The generic forms take the addresses of their values, of the type the place points to: __atomic_load(place, ret,
  // order) puts the value in *ret, __atomic_store(place, val, order) stores *val, __atomic_exchange(place, val, ret,
  // order) both (OpenSSL's threads_pthread.c's `__atomic_load(val, ret, __ATOMIC_ACQUIRE)` of a uint64_t, and
  // `__atomic_store(p, v, __ATOMIC_RELEASE)` of a void*).
  auto address = [&](size_t i) { return convert(rvalue(c->args[i]), types.pointer(types.voidType()), c, true).text; };
  if (name == "__atomic_load")
  {
    arguments(3);
    std::string ret = address(1), r = newTemp();
    append(fn, "  ", r, " = load atomic ", ty, ", ptr ", at, " ", order(2, {3, 4}), align, "\n");
    append(fn, "  store ", ty, " ", r, ", ptr ", ret, align, "\n");
    return Value{"", types.voidType(), false};
  }
  if (name == "__atomic_store")
  {
    arguments(3);
    std::string val = address(1), v = newTemp();
    append(fn, "  ", v, " = load ", ty, ", ptr ", val, align, "\n");
    append(fn, "  store atomic ", ty, " ", v, ", ptr ", at, " ", order(2, {1, 2, 4}), align, "\n");
    return Value{"", types.voidType(), false};
  }
  if (name == "__atomic_exchange")
  {
    arguments(4);
    std::string val = address(1), ret = address(2), v = newTemp(), old = newTemp();
    append(fn, "  ", v, " = load ", ty, ", ptr ", val, align, "\n");
    append(fn, "  ", old, " = atomicrmw xchg ptr ", at, ", ", ty, " ", v, " ", order(3, {}), align, "\n");
    append(fn, "  store ", ty, " ", old, ", ptr ", ret, align, "\n");
    return Value{"", types.voidType(), false};
  }
  if (name == "__atomic_compare_exchange_n" || name == "__atomic_compare_exchange")
  {
    // (place, expected's address, desired, weak, success's order, failure's order): whether *place held *expected
    // and now holds desired; where it did not, *expected is what it held, as clang branches to store it. The generic
    // form takes desired's address.
    arguments(6);
    std::string expectedAt = address(1);
    std::string desired;
    if (name == "__atomic_compare_exchange")
    {
      std::string desiredAt = address(2);
      desired = newTemp();
      append(fn, "  ", desired, " = load ", ty, ", ptr ", desiredAt, align, "\n");
    }
    else
      desired = value(2);
    std::optional<int64_t> weak = evalConst(c->args[3], 0);
    if (!weak)
      rvalue(c->args[3]); // (a strong one where it is no constant: it does what a weak one may)
    std::string success = order(4, {}), failure = order(5, {3, 4});
    std::string expected = newTemp(), pair = newTemp(), old = newTemp(), held = newTemp();
    append(fn, "  ", expected, " = load ", ty, ", ptr ", expectedAt, align, "\n");
    append(fn, "  ", pair, " = cmpxchg ", (weak && *weak ? "weak " : ""), "ptr ", at, ", ", ty, " ", expected, ", ", ty,
          " ", desired, " ", success, " ", failure, align, "\n");
    append(fn, "  ", old, " = extractvalue { ", ty, ", i1 } ", pair, ", 0\n");
    append(fn, "  ", held, " = extractvalue { ", ty, ", i1 } ", pair, ", 1\n");
    std::string storeL = newLabel("cmpxchg.store"), doneL = newLabel("cmpxchg.done");
    append(fn, "  br i1 ", held, ", label %", doneL, ", label %", storeL, "\n");
    startBlock(storeL);
    append(fn, "  store ", ty, " ", old, ", ptr ", expectedAt, align, "\n");
    emitBranch(doneL);
    startBlock(doneL);
    return Value{held, types.boolType(), false};
  }
  unsupported(c, "GCC's atomic builtin " + name);
}

// GCC's overflow builtins (gcc_atomics.hpp's gccOverflow), as clang builds them: the operands, evaluated in order, each
// extended to an integer that holds every value of the two operands' types and the result's (signed where one of them
// is, an unsigned one's width a bit more then: clang's width, here the next of 8 to 128 bits, which holds them too),
// LLVM's operation with overflow on it, then the result truncated to the integer the third argument points to and
// stored there (the true result's low bits, wrapped where it did not fit), and whether it did not fit: the operation's
// overflow, or the truncation's, where extending it back gives another value.
auto codegen::Emitter::overflowBuiltin(NameExpr* n, CallExpr* c) -> std::optional<Value>
{
  if (n->name.parts.size() != 1 || n->name.parts[0].symbol == UINT32_MAX)
    return std::nullopt;
  std::string name = sym(n->name.parts[0].symbol);
  if (!gccOverflow(name))
    return std::nullopt;
  if (c->args.size() != 3)
    fail(c, name + " with " + std::to_string(c->args.size()) + " arguments: it takes two integers and the result's address");
  auto plain = [&](Expr* e) { return e->ty ? types.unqualified(types.stripRef(e->ty)) : nullptr; };
  auto integer = [&](const Ty* t) { return t && (t->kind == TyKind::Int || t->kind == TyKind::Char) ? t : nullptr; };
  auto named = [&](const Ty* t) { return t ? types.toString(t, &symbols) : std::string("?"); };
  const Ty* left = integer(plain(c->args[0]));
  const Ty* right = integer(plain(c->args[1]));
  const Ty* place = plain(c->args[2]);
  const Ty* result = place && place->kind == TyKind::Pointer && place->inner && !place->inner->isConst
                       ? integer(types.unqualified(place->inner)) : nullptr;
  for (size_t i = 0; i < 2; ++i)
    if (!(i ? right : left))
      fail(c, name + " of " + named(plain(c->args[i])) + ", which is no integer: its operands are integers");
  if (!result)
    fail(c, name + " into " + named(place) + ", which is no pointer to an integer that is not const: its result goes there");
  bool isSigned = !left->isUnsigned || !right->isUnsigned || !result->isUnsigned;
  unsigned bits = 0;
  for (const Ty* t : {left, right, result})
    bits = std::max(bits, unsigned(t->bits) + (isSigned && t->isUnsigned ? 1u : 0u));
  std::string op = name.substr(std::string_view("__builtin_").size(), 3);
  // (a product of more than 64 bits: clang multiplies mixed signs otherwise, as LLVM's i128 one may call compiler-rt's
  // __muloti4, which GCC's runtime has not)
  if (bits > (op == "mul" ? 64u : 128u))
    unsupported(c, name + " of " + named(left) + " and " + named(right) + " into " + named(result) + " (a " + op + " of " +
                       std::to_string(bits) + " bits)");
  unsigned width = bits <= 8 ? 8 : bits <= 16 ? 16 : bits <= 32 ? 32 : bits <= 64 ? 64 : 128;
  std::string e = "i" + std::to_string(width);
  auto operand = [&](size_t i, const Ty* t)
  {
    std::string v = convert(rvalue(c->args[i]), t, c).text;
    if (t->bits == width)
      return v;
    std::string x = newTemp();
    append(fn, "  ", x, " = ", (t->isUnsigned ? "zext " : "sext "), llType(t, c), " ", v, " to ", e, "\n");
    return x;
  };
  std::string a = operand(0, left);
  std::string b = operand(1, right);
  std::string at = convert(rvalue(c->args[2]), types.pointer(types.voidType()), c, true).text;
  std::string intrinsic = "@llvm." + std::string(isSigned ? "s" : "u") + op + ".with.overflow." + e;
  if (declaredNames.claim(intrinsic))
    append(decls, "declare {", e, ", i1} ", intrinsic, "(", e, ", ", e, ")\n");
  std::string pair = newTemp(), value = newTemp(), over = newTemp();
  append(fn, "  ", pair, " = call {", e, ", i1} ", intrinsic, "(", e, " ", a, ", ", e, " ", b, ")\n");
  append(fn, "  ", value, " = extractvalue {", e, ", i1} ", pair, ", 0\n");
  append(fn, "  ", over, " = extractvalue {", e, ", i1} ", pair, ", 1\n");
  std::string ty = llType(result, c);
  if (result->bits < width)
  {
    std::string cut = newTemp(), back = newTemp(), lost = newTemp(), either = newTemp();
    append(fn, "  ", cut, " = trunc ", e, " ", value, " to ", ty, "\n");
    append(fn, "  ", back, " = ", (result->isUnsigned ? "zext " : "sext "), ty, " ", cut, " to ", e, "\n");
    append(fn, "  ", lost, " = icmp ne ", e, " ", value, ", ", back, "\n");
    append(fn, "  ", either, " = or i1 ", over, ", ", lost, "\n");
    value = cut;
    over = either;
  }
  fn += std::string("  store ") + (place->inner->isVolatile ? "volatile " : "") + ty + " " + value + ", ptr " + at + ", align " +
        std::to_string(sizeOf(result, c)) + "\n";
  return Value{over, types.boolType(), false};
}

// clang's type-generic builtins (gcc_atomics.hpp's gccGeneric), as clang builds them. __builtin_clzg, __builtin_ctzg and
// __builtin_popcountg: llvm.ctlz, llvm.cttz and llvm.ctpop of the operand's own width, an unsigned integer's, the count an
// int. A zero's clz and ctz are the second argument where one is given (an int, evaluated after the operand), and
// otherwise its width, as __builtin_clz's are here (clang leaves them undefined). __builtin_assume: no code, its condition
// not evaluated, as clang leaves one with side effects (one without only lets its optimizer assume it).
auto codegen::Emitter::genericBuiltin(NameExpr* n, CallExpr* c) -> std::optional<Value>
{
  if (n->name.parts.size() != 1 || n->name.parts[0].symbol == UINT32_MAX)
    return std::nullopt;
  std::string name = sym(n->name.parts[0].symbol);
  GccGeneric kind = gccGeneric(name);
  if (kind == GccGeneric::None)
    return std::nullopt;
  if (kind == GccGeneric::Void)
  {
    if (c->args.size() != 1)
      fail(c, name + " with " + std::to_string(c->args.size()) + " arguments: it takes a condition");
    return Value{"", types.voidType(), false};
  }
  bool count = name == "__builtin_popcountg";
  if (c->args.empty() || c->args.size() > (count ? 1u : 2u))
    fail(c, name + " with " + std::to_string(c->args.size()) + " arguments: it takes an unsigned integer" +
                (count ? std::string() : ", and the int a zero gives"));
  const Ty* operand = c->args[0]->ty ? types.unqualified(types.stripRef(c->args[0]->ty)) : nullptr;
  if (!operand || !(operand->kind == TyKind::Int || operand->kind == TyKind::Char) || !operand->isUnsigned)
    fail(c, name + " of " + (operand ? types.toString(operand, &symbols) : std::string("?")) +
                ", which is no unsigned integer: its operand is one, as clang's");
  std::string iN = "i" + std::to_string(operand->bits);
  std::string v = convert(rvalue(c->args[0]), operand, c).text;
  std::string fallback = c->args.size() == 2 ? convert(rvalue(c->args[1]), types.intType(32), c).text : std::string();
  std::string op = name == "__builtin_clzg" ? "llvm.ctlz." : name == "__builtin_ctzg" ? "llvm.cttz." : "llvm.ctpop.";
  std::string r = count ? sseCall(sseIntrinsic(op + iN, iN, iN), iN, iN + " " + v)
                        : sseCall(sseIntrinsic(op + iN, iN, iN + ", i1"), iN, iN + " " + v + ", i1 false");
  if (operand->bits != 32)
  {
    std::string sized = newTemp();
    append(fn, "  ", sized, " = ", operand->bits > 32 ? "trunc " : "zext ", iN, " ", r, " to i32\n");
    r = sized;
  }
  if (!fallback.empty())
  {
    std::string zero = newTemp(), chosen = newTemp();
    append(fn, "  ", zero, " = icmp eq ", iN, " ", v, ", 0\n");
    append(fn, "  ", chosen, " = select i1 ", zero, ", i32 ", fallback, ", i32 ", r, "\n");
    r = chosen;
  }
  return Value{r, types.intType(32)};
}

auto codegen::Emitter::cpuidMacro(NameExpr* n, CallExpr* c) -> std::optional<Value>
{
  if (n->name.parts.size() != 1 || n->name.parts[0].symbol == UINT32_MAX)
    return std::nullopt;
  std::string name = sym(n->name.parts[0].symbol);
  if (!gccCpuid(name))
    return std::nullopt;
  if (sh.target.arm64())
    unsupported(c, name + " (x86's cpuid instruction) for " + sh.target.triple);
  // (no check of the highest leaf, as the macros' asm makes none: __get_cpuid's, gccBuiltin)
  bool withSubleaf = name == "__cpuid_count";
  size_t count = withSubleaf ? 6 : 5;
  if (c->args.size() != count)
    fail(c, name + " with " + std::to_string(c->args.size()) + " arguments: cpuid.h's takes the leaf" + (withSubleaf ? ", the subleaf" : "") +
              " and the four variables eax, ebx, ecx and edx go into");
  auto named = [&](const Ty* t) { return t ? types.toString(t, &symbols) : std::string("?"); };
  const Ty* u32 = types.intType(32, true);
  std::string leaf = convert(rvalue(c->args[0]), u32, c).text;
  std::string subleaf = withSubleaf ? convert(rvalue(c->args[1]), u32, c).text : "0";
  std::vector<std::string> places;
  std::vector<bool> isVolatile;
  for (size_t i = count - 4; i < count; ++i)
  {
    const Ty* t = c->args[i]->ty ? types.stripRef(c->args[i]->ty) : nullptr;
    if (!t || t->kind != TyKind::Int || t->bits != 32 || t->isConst)
      fail(c->args[i], name + " into " + named(t) + ": each register goes into a variable of a 32-bit integer that is not const");
    places.push_back(lvalue(c->args[i]));
    isVolatile.push_back(t->isVolatile);
  }
  std::string regs = newTemp();
  append(fn, "  ", regs, " = call { i32, i32, i32, i32 } asm sideeffect \"cpuid\", \"={ax},={bx},={cx},={dx},{ax},{cx},~{dirflag},~{fpsr},~{flags}\"(i32 ",
        leaf, ", i32 ", subleaf, ")\n");
  for (size_t i = 0; i < 4; ++i)
  {
    std::string v = newTemp();
    append(fn, "  ", v, " = extractvalue { i32, i32, i32, i32 } ", regs, ", ", decimal(i), "\n");
    append(fn, std::string("  store "), (isVolatile[i] ? "volatile " : ""), "i32 ", v, ", ptr ", places[i], ", align 4\n");
  }
  return Value{"", types.voidType(), false};
}
