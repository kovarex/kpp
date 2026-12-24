// struct Emitter's members: GCC's asm statement; their declarations in InlineAsm.hpp, part of the struct's body in
// Codegen/Emitter.hpp. Since 2026-12-01 (SDL3's cpuid, xgetbv and pause, which the parser had skipped and code
// generation refused): an asm statement is built as clang 19 builds it (CodeGenFunction::EmitAsmStmt: the template
// as GCCAsmStmt::generateAsmString writes it, the constraints as SimplifyConstraint does, the clobbers, the target's
// own and the call's attributes) and checked as clang checks it (Sema::ActOnGCCAsmStmt), on x86-64 and on arm64.
// What clang takes and this does not build yet is "codegen does not support ... yet": asm goto, MSVC's __asm, the
// unwind clobber, an operand in a register that is no integer, pointer, float or double (a class, a vector), and the
// constraints that need more than their letter (x86's flag outputs, k, Y, W, s, C and G; arm64's z, U, Y, Z and S;
// the immediate floats E and F, the address p, the memories V, < and >).
#include "Emitter.hpp"

namespace
{
  // A constraint as clang reads it (TargetInfo::ConstraintInfo).
  struct AsmConstraint
  {
    std::string written;
    bool readWrite = false, earlyClobber = false, allowsRegister = false, allowsMemory = false, immediate = false;
    bool hasMatchingInput = false;
    int tied = -1;                             // an input's output, by its number or [name]
    int64_t low = INT64_MIN, high = INT64_MAX; // an immediate's range (x86's I, J, K, M, N and O)
    bool byteMask = false;                     // x86's L: 0xff, 0xffff or 0xffffffff
    std::string notBuilt;                      // what clang takes and this does not build yet
  };

  enum class Reading : uint8_t { Ok, Invalid, NotBuilt };

  // A target's own letter (clang's validateAsmConstraint): x86-64's registers by name, its kinds of registers and
  // its immediates; arm64's vector registers and its memory by a base register, its immediates unchecked.
  Reading targetLetter(char letter, bool arm64, AsmConstraint& c)
  {
    auto notBuilt = [&]
    {
      c.notBuilt = "the asm constraint '" + c.written + "'";
      return Reading::NotBuilt;
    };
    auto range = [&](int64_t low, int64_t high)
    {
      c.immediate = true;
      c.low = low;
      c.high = high;
      return Reading::Ok;
    };
    if (arm64)
      switch (letter)
      {
        case 'w': case 'x': case 'y': c.allowsRegister = true; return Reading::Ok;
        case 'Q': c.allowsMemory = true; return Reading::Ok;
        case 'I': case 'J': case 'K': case 'L': case 'M': case 'N': return Reading::Ok; // (a constant clang does not check)
        case 'z': case 'U': case 'Y': case 'Z': case 'S': case '@': return notBuilt();
        default: return Reading::Invalid;
      }
    switch (letter)
    {
      case 'a': case 'b': case 'c': case 'd': case 'S': case 'D': case 'A': case 't': case 'u': case 'q': case 'Q':
      case 'R': case 'l': case 'x': case 'v': case 'y':
        c.allowsRegister = true;
        return Reading::Ok;
      case 'f':
        if (c.written[0] == '=')
          return Reading::Invalid; // (clang's: an x87 register is no output)
        c.allowsRegister = true;
        return Reading::Ok;
      case 'e': case 'Z': c.immediate = true; return Reading::Ok;
      case 'I': return range(0, 31);
      case 'J': return range(0, 63);
      case 'K': return range(-128, 127);
      case 'M': return range(0, 3);
      case 'N': return range(0, 255);
      case 'O': return range(0, 127);
      case 'L':
        c.immediate = c.byteMask = true;
        return Reading::Ok;
      case 'k': case 'Y': case 'W': case 's': case 'C': case 'G': case '@': return notBuilt();
      default: return Reading::Invalid;
    }
  }

  // Reads c.written as clang's validateOutputConstraint does (outputs null) or its validateInputConstraint (outputs:
  // the statement's, read before; names: theirs, for an input's [name]).
  Reading readConstraint(AsmConstraint& c, bool arm64, std::vector<AsmConstraint>* outputs, const std::vector<std::string>& names)
  {
    const std::string& w = c.written;
    const bool output = !outputs;
    if (w.empty() || (output && w[0] != '=' && w[0] != '+'))
      return Reading::Invalid;
    c.readWrite = output && w[0] == '+';
    auto tie = [&](size_t n)
    {
      AsmConstraint& o = (*outputs)[n];
      if (o.readWrite || (c.tied >= 0 && size_t(c.tied) != n))
        return false;
      if (!o.allowsRegister)
      {
        c.notBuilt = "an asm input tied to an output in memory"; // (clang's is the address, an operand of its own)
        return false;
      }
      // (clang copies the output's flags, ConstraintInfo::setTiedOperand)
      c.readWrite = o.readWrite;
      c.earlyClobber = o.earlyClobber;
      c.allowsRegister = o.allowsRegister;
      c.allowsMemory = o.allowsMemory;
      c.immediate = o.immediate;
      c.tied = int(n);
      o.hasMatchingInput = true;
      return true;
    };
    for (size_t i = output ? 1 : 0; i < w.size(); ++i)
    {
      char ch = w[i];
      switch (ch)
      {
        case '&':
          if (!output)
            return Reading::Invalid;
          c.earlyClobber = true;
          break;
        case 'r': c.allowsRegister = true; break;
        case 'm': case 'o': c.allowsMemory = true; break;
        case 'g': case 'X': c.allowsRegister = c.allowsMemory = true; break;
        case ',':
          if (output && i + 1 < w.size() && (w[i + 1] == '=' || w[i + 1] == '+'))
            ++i;
          break;
        case '#':
          while (i + 1 < w.size() && w[i + 1] != ',')
            ++i;
          break;
        case '%': case '?': case '!': case '*': case 'i': break;
        case 'n':
          if (!output)
            c.immediate = true;
          break;
        case 'V': case '<': case '>': case 'E': case 'F': case 'p':
          c.notBuilt = "the asm constraint '" + w + "'";
          return Reading::NotBuilt;
        case '[':
        {
          size_t close = w.find(']', i);
          if (output || close == std::string::npos)
            return Reading::Invalid;
          std::string name = w.substr(i + 1, close - i - 1);
          auto at = std::find(names.begin(), names.end(), name);
          if (name.empty() || at == names.end())
            return Reading::Invalid;
          if (!tie(size_t(at - names.begin())))
            return c.notBuilt.empty() ? Reading::Invalid : Reading::NotBuilt;
          i = close;
          break;
        }
        default:
          if (!output && isdigit((unsigned char)ch))
          {
            size_t end = i;
            while (end + 1 < w.size() && isdigit((unsigned char)w[end + 1]))
              ++end;
            size_t n = end - i < 9 ? size_t(std::stoul(w.substr(i, end - i + 1))) : SIZE_MAX;
            if (n >= outputs->size())
              return Reading::Invalid;
            if (!tie(n))
              return c.notBuilt.empty() ? Reading::Invalid : Reading::NotBuilt;
            i = end;
            break;
          }
          if (Reading r = targetLetter(ch, arm64, c); r != Reading::Ok)
            return r;
      }
    }
    if (output && ((c.earlyClobber && c.readWrite && !c.allowsRegister) || (!c.allowsRegister && !c.allowsMemory)))
      return Reading::Invalid;
    return Reading::Ok;
  }

  // clang's SimplifyConstraint: the constraint LLVM reads, from w[from] on (after an output's '=' or '+'): '*', '?',
  // '!', '=' and '+' dropped, '#' and what follows it in its alternative too, alternatives separated by '|', g as
  // imr, an input's [name] its output's number, and on x86-64 the registers by name in braces (a as {ax}).
  std::string simplifiedConstraint(const std::string& w, size_t from, bool arm64, const std::vector<std::string>& names)
  {
    std::string r;
    for (size_t i = from; i < w.size(); ++i)
    {
      char ch = w[i];
      switch (ch)
      {
        case '*': case '?': case '!': case '=': case '+': break;
        case '#':
          while (i + 1 < w.size() && w[i + 1] != ',')
            ++i;
          break;
        case '&': case '%':
          r += ch;
          while (i + 1 < w.size() && w[i + 1] == ch)
            ++i;
          break;
        case ',': r += '|'; break;
        case 'g': r += "imr"; break;
        case '[':
        {
          size_t close = w.find(']', i);
          r += std::to_string(std::find(names.begin(), names.end(), w.substr(i + 1, close - i - 1)) - names.begin());
          i = close;
          break;
        }
        default:
        {
          static const std::pair<char, const char*> x86Registers[] = {{'a', "{ax}"}, {'b', "{bx}"}, {'c', "{cx}"}, {'d', "{dx}"},
                                                                       {'S', "{si}"}, {'D', "{di}"}, {'t', "{st}"},
                                                                       {'u', "{st(1)}"}};
          const char* named = nullptr;
          for (auto [letter, braced] : x86Registers)
            if (!arm64 && ch == letter)
              named = braced;
          if (named)
            r += named;
          else
            r += ch;
        }
      }
    }
    return r;
  }

  // x86-64's register an operand's constraint names (clang's getConstraintRegister: its first letter a, b, c, d, S or
  // D), which no clobber may name; empty for another constraint, and on arm64.
  std::string constraintRegister(const std::string& w, bool arm64)
  {
    if (arm64)
      return std::string();
    for (char ch : w)
      if (isalpha((unsigned char)ch) || ch == '@')
        switch (ch)
        {
          case 'a': return "ax";
          case 'b': return "bx";
          case 'c': return "cx";
          case 'd': return "dx";
          case 'S': return "si";
          case 'D': return "di";
          default: return std::string();
        }
    return std::string();
  }

  // The target's registers by the numbers GCC gives them (clang 19's GCCRegNames for X86 and AArch64): a clobber names
  // one by its name or its number.
  std::vector<std::string> numberedRegisters(bool arm64)
  {
    std::vector<std::string> n;
    auto run = [&](const char* prefix, int from, int to, const char* suffix = "")
    {
      for (int i = from; i <= to; ++i)
        n.push_back(prefix + std::to_string(i) + suffix);
    };
    auto add = [&](std::initializer_list<const char*> names) { n.insert(n.end(), names.begin(), names.end()); };
    if (arm64)
    {
      run("w", 0, 30);
      add({"wsp"});
      run("x", 0, 28);
      add({"fp", "lr", "sp"});
      run("s", 0, 31);
      run("d", 0, 31);
      run("v", 0, 31);
      run("z", 0, 31);
      run("p", 0, 15);
      run("pn", 0, 15);
      add({"za", "zt0"});
      return n;
    }
    add({"ax", "dx", "cx", "bx", "si", "di", "bp", "sp", "st"});
    run("st(", 1, 7, ")");
    add({"argp", "flags", "fpcr", "fpsr", "dirflag", "frame"});
    run("xmm", 0, 7);
    run("mm", 0, 7);
    run("r", 8, 15);
    run("xmm", 8, 15);
    run("ymm", 0, 15);
    run("xmm", 16, 31);
    run("ymm", 16, 31);
    run("zmm", 0, 31);
    run("k", 0, 7);
    add({"cr0", "cr2", "cr3", "cr4", "cr8", "dr0", "dr1", "dr2", "dr3", "dr6", "dr7"});
    run("bnd", 0, 3);
    run("tmm", 0, 7);
    run("r", 16, 31);
    return n;
  }

  // A number written in decimal without a leading zero: clang reads 0x10 and 010 as C does, which no clobber here
  // has needed.
  std::optional<size_t> decimal(std::string_view s)
  {
    if (s.empty() || s.size() > 4 || (s.size() > 1 && s[0] == '0') || s.find_first_not_of("0123456789") != std::string_view::npos)
      return std::nullopt;
    return size_t(std::stoul(std::string(s)));
  }

  // A clobber's register as clang 19 writes it (getNormalizedGCCRegisterName: the '%' or '#' before it dropped, a
  // number GCC's name for it, an arm64 alias its register, another name as written) and the register it is a part of
  // (ReturnCanonical: x86's eax is ax), which no operand's constraint may name; nothing for a name the target has not.
  std::optional<std::pair<std::string, std::string>> clobberedRegister(std::string_view name, bool arm64)
  {
    static const std::vector<std::string> x86Names = numberedRegisters(false), arm64Names = numberedRegisters(true);
    const std::vector<std::string>& names = arm64 ? arm64Names : x86Names;
    if (!name.empty() && (name[0] == '%' || name[0] == '#'))
      name.remove_prefix(1);
    if (name.empty())
      return std::nullopt;
    if (isdigit((unsigned char)name[0]))
    {
      std::optional<size_t> n = decimal(name);
      if (!n || *n >= names.size())
        return std::nullopt;
      return std::pair{names[*n], names[*n]};
    }
    std::string spelled(name);
    if (std::find(names.begin(), names.end(), spelled) != names.end())
      return std::pair{spelled, spelled};
    if (arm64)
    {
      // (clang's aliases: w31 is wsp, x31 sp, r0 to r28 x0 to x28, r29 and x29 fp, r30 and x30 lr)
      std::string to = spelled == "w31" ? "wsp" : spelled == "x31" ? "sp" : spelled == "x29" || spelled == "r29" ? "fp"
                     : spelled == "x30" || spelled == "r30"         ? "lr" : "";
      if (to.empty() && spelled[0] == 'r')
        if (std::optional<size_t> n = decimal(name.substr(1)); n && *n <= 28)
          to = "x" + std::to_string(*n);
      if (to.empty())
        return std::nullopt;
      return std::pair{to, to};
    }
    // (clang's other names of x86's general registers: al, ah, eax and rax are ax's, r8d, r8w and r8b r8's)
    static const std::pair<const char*, const char*> parts[] = {
      {"al", "ax"}, {"ah", "ax"}, {"eax", "ax"}, {"rax", "ax"}, {"bl", "bx"}, {"bh", "bx"}, {"ebx", "bx"}, {"rbx", "bx"},
      {"cl", "cx"}, {"ch", "cx"}, {"ecx", "cx"}, {"rcx", "cx"}, {"dl", "dx"}, {"dh", "dx"}, {"edx", "dx"}, {"rdx", "dx"},
      {"esi", "si"}, {"rsi", "si"}, {"edi", "di"}, {"rdi", "di"}, {"esp", "sp"}, {"rsp", "sp"}, {"ebp", "bp"}, {"rbp", "bp"}};
    for (auto [part, whole] : parts)
      if (spelled == part)
        return std::pair{spelled, std::string(whole)};
    if (spelled.size() >= 3 && spelled[0] == 'r' && strchr("dwb", spelled.back()))
      if (std::optional<size_t> n = decimal(name.substr(1, name.size() - 2)); n && *n >= 8 && *n <= 31)
        return std::pair{spelled, "r" + std::to_string(*n)};
    return std::nullopt;
  }

  // A piece of a template: text as LLVM reads it, or an operand with its modifier (`%k1`).
  struct AsmPiece
  {
    std::string text;
    int operand = -1;
    char modifier = 0;
  };

  // clang's GCCAsmStmt::AnalyzeAsmString of a template with operands: its text with '$' doubled and on x86-64 the
  // dialects' braces as LLVM's `$(`, `$|` and `$)`; `%%`, `%{` and `%}` the character, `%=` a number of its own for
  // each asm in the output (`${:uid}`); `%N`, `%xN`, `%[name]` and `%x[name]` an operand. error: clang's message.
  std::vector<AsmPiece> templatePieces(std::string_view t, bool variants, size_t operands,
                                       const std::function<int(std::string_view)>& named, std::string& error)
  {
    std::vector<AsmPiece> pieces;
    std::string text;
    auto operand = [&](int n, char modifier)
    {
      if (!text.empty())
        pieces.push_back({std::move(text)});
      text.clear();
      pieces.push_back({std::string(), n, modifier});
    };
    for (size_t i = 0; i < t.size();)
    {
      char c = t[i++];
      switch (c)
      {
        case '$': text += "$$"; continue;
        case '{': text += variants ? "$(" : "{"; continue;
        case '|': text += variants ? "$|" : "|"; continue;
        case '}': text += variants ? "$)" : "}"; continue;
        case '%': break;
        default: text += c; continue;
      }
      error = "invalid % escape in inline assembly string";
      if (i == t.size())
        return {};
      char e = t[i++];
      if (e == '%' || e == '{' || e == '}')
      {
        text += e;
        continue;
      }
      if (e == '=')
      {
        text += "${:uid}";
        continue;
      }
      char modifier = 0;
      if (isalpha((unsigned char)e))
      {
        if (i == t.size())
          return {};
        modifier = e;
        e = t[i++];
      }
      if (isdigit((unsigned char)e))
      {
        uint64_t n = uint64_t(e - '0');
        while (i < t.size() && isdigit((unsigned char)t[i]) && n < operands)
          n = n * 10 + uint64_t(t[i++] - '0');
        if (n >= operands)
        {
          error = "invalid operand number in inline asm string";
          return {};
        }
        operand(int(n), modifier);
        continue;
      }
      if (e != '[')
        return {};
      size_t close = t.find(']', i);
      if (close == std::string_view::npos)
      {
        error = "unterminated symbolic operand name in inline asm string";
        return {};
      }
      int n = close == i ? -1 : named(t.substr(i, close - i));
      if (n < 0)
      {
        error = std::string(close == i ? "empty" : "unknown") + " symbolic operand name in inline asm string";
        return {};
      }
      operand(n, modifier);
      i = close + 1;
    }
    error.clear();
    if (!text.empty())
      pieces.push_back({std::move(text)});
    return pieces;
  }

  // An IR string's text: the bytes LLVM reads back, every one that is no plain character as \XX, and so '@', '%'
  // and '!', which the module's assembly scans the text for (a global's name, a type's, a metadata id), as two
  // hexadecimal digits too.
  std::string irStringText(std::string_view bytes)
  {
    std::string r;
    for (unsigned char c : bytes)
      if (c >= 0x20 && c < 0x7F && !strchr("\"\\@%!", c))
        r += char(c);
      else
      {
        char hex[4];
        snprintf(hex, sizeof hex, "\\%02X", c);
        r += hex;
      }
    return r;
  }
}

auto codegen::Emitter::asmStatement(AsmStmt* s) -> void
{
  if (!s->gnu)
    unsupported(s, "MSVC's __asm statement");
  if (s->isGoto)
    unsupported(s, "asm goto");
  const bool arm64 = sh.target.arm64();
  // A string of the statement, its literals' bytes (adjacent ones joined, as C joins them).
  auto text = [&](LiteralExpr* l) -> std::string
  {
    std::string spliced, bytes;
    const std::vector<Token>& toks = *literalFile(l)->tokens;
    for (size_t i = l->token; i < toks.size() && toks[i].getKind() == TokenKind::String; ++i)
    {
      std::string_view spelling = literalSpelling(l, uint32_t(i), spliced);
      if ((!spelling.starts_with("\"") && !spelling.starts_with("R\"")) || !decodeNarrowString(spelling, bytes))
        fail(l, "an asm statement's strings are narrow string literals: " + std::string(spelling) + " is not one");
    }
    return bytes;
  };
  auto named = [&](const AsmStmt::Operand& o) { return o.name == UINT32_MAX ? std::string() : sym(o.name); };
  auto typeName = [&](const Ty* t) { return types.toString(t, &symbols); };
  auto plain = [&](const Ty* t) { return types.unqualified(types.stripRef(t)); };

  // The constraints, read as clang reads them.
  std::vector<AsmConstraint> outs(s->outputs.size()), ins(s->inputs.size());
  std::vector<std::string> outNames;
  auto read = [&](AsmConstraint& c, const AsmStmt::Operand& o, std::vector<AsmConstraint>* outputs)
  {
    c.written = text(o.constraint);
    Reading r = readConstraint(c, arm64, outputs, outNames);
    if (r == Reading::Invalid)
      fail(o.constraint, std::string("invalid ") + (outputs ? "input" : "output") + " constraint '" + c.written + "' in asm");
    if (r == Reading::NotBuilt)
      unsupported(o.constraint, c.notBuilt);
  };
  for (size_t i = 0; i < outs.size(); ++i)
  {
    outNames.push_back(named(s->outputs[i]));
    read(outs[i], s->outputs[i], nullptr);
  }
  for (size_t j = 0; j < ins.size(); ++j)
    read(ins[j], s->inputs[j], &outs);
  // (every constraint has as many alternatives as the others, clang's err_asm_unexpected_constraint_alternatives)
  size_t alternatives = 0;
  for (size_t k = 0; k < outs.size() + ins.size(); ++k)
  {
    const AsmConstraint& c = k < outs.size() ? outs[k] : ins[k - outs.size()];
    size_t count = size_t(std::count(c.written.begin(), c.written.end(), ',')) + 1;
    if (k && count != alternatives)
      fail(k < outs.size() ? s->outputs[k].constraint : s->inputs[k - outs.size()].constraint,
           "asm constraint has an unexpected number of alternatives: " + std::to_string(alternatives) + " vs " +
             std::to_string(count));
    alternatives = count;
  }

  // The template's pieces (GCC's basic asm, with no colon, names no operand: its text as written, '$' doubled).
  std::string templ = text(s->templ);
  std::vector<AsmPiece> pieces;
  if (s->basic)
  {
    AsmPiece whole;
    for (char c : templ)
      whole.text += c == '$' ? std::string("$$") : std::string(1, c);
    pieces.push_back(whole);
  }
  else
  {
    size_t plus = size_t(std::count_if(outs.begin(), outs.end(), [](const AsmConstraint& c) { return c.readWrite; }));
    auto byName = [&](std::string_view name) -> int
    {
      for (size_t i = 0; i < s->outputs.size(); ++i)
        if (named(s->outputs[i]) == name)
          return int(i);
      for (size_t j = 0; j < s->inputs.size(); ++j)
        if (named(s->inputs[j]) == name)
          return int(outs.size() + j);
      return -1;
    };
    std::string error;
    pieces = templatePieces(templ, !arm64, outs.size() + plus + ins.size(), byName, error);
    if (!error.empty())
      fail(s->templ, error);
  }
  auto mentioned = [&](size_t operand)
  {
    return std::any_of(pieces.begin(), pieces.end(), [&](const AsmPiece& p) { return p.operand == int(operand); });
  };

  // The operands' types: in a register an integer, a pointer, float or double; in memory any object.
  auto scalar = [&](const Ty* t)
  {
    t = plain(t);
    switch (t->kind)
    {
      case TyKind::Bool: case TyKind::Char: case TyKind::Enum: case TyKind::Pointer: return true;
      case TyKind::Int: return t->bits <= 64;
      case TyKind::Float: return t->bits == 32 || t->bits == 64;
      default: return false;
    }
  };
  auto lvalueOperand = [&](Expr* e) { return isLvalueExpression(e) || (e->ty && e->ty->kind == TyKind::LRef); };
  std::vector<const Ty*> outTypes, inTypes;
  for (size_t i = 0; i < outs.size(); ++i)
  {
    Expr* e = s->outputs[i].expr;
    const Ty* t = e->ty ? types.stripRef(e->ty) : nullptr;
    if (!t || !t->isKnown())
      fail(e, "an asm output of a type not known here");
    if (!lvalueOperand(e) || t->isConst)
      fail(e, "invalid lvalue in asm output");
    if (bindsBitField(e))
      unsupported(e, "an asm output into a bit-field");
    if (!outs[i].allowsMemory && !scalar(t))
      unsupported(e, "an asm output of " + typeName(t) + " in a register");
    outTypes.push_back(t);
  }
  for (size_t j = 0; j < ins.size(); ++j)
  {
    Expr* e = s->inputs[j].expr;
    const Ty* t = e->ty ? types.stripRef(e->ty) : nullptr;
    if (!t || !t->isKnown())
      fail(e, "an asm input of a type not known here");
    const AsmConstraint& c = ins[j];
    if (!c.allowsRegister && c.allowsMemory)
    {
      if (!lvalueOperand(e))
        fail(e, "invalid lvalue in asm input for constraint '" + c.written + "'");
      if (bindsBitField(e))
        unsupported(e, "an asm input of a bit-field in memory");
    }
    else
    {
      // (its value: an array or a function its address, as C converts it)
      if (plain(t)->kind == TyKind::Array)
        t = types.pointer(plain(t)->inner);
      else if (plain(t)->kind == TyKind::Function)
        t = types.pointer(plain(t));
      if (!scalar(t))
        unsupported(e, "an asm input of " + typeName(t) + (c.allowsRegister ? " in a register" : ""));
    }
    inTypes.push_back(t);
  }

  // An input tied to an output (`"0"(x)`): clang's checks of the two types. Of one size and kind they are one; of two
  // sizes the smaller is extended where the template does not name it; else an integer constant it does not name is
  // converted to the output's type.
  auto bits = [&](const Ty* t) { return sizeOf(plain(t), s) * 8; };
  auto floating = [&](const Ty* t) { return plain(t)->kind == TyKind::Float; };
  std::vector<bool> convertedToOutput(ins.size(), false);
  for (size_t j = 0; j < ins.size(); ++j)
  {
    if (ins[j].tied < 0)
      continue;
    size_t i = size_t(ins[j].tied);
    const Ty* out = outTypes[i];
    const Ty* in = inTypes[j];
    uint64_t outBits = bits(out), inBits = bits(in);
    if (!scalar(out) || floating(out) != floating(in))
      unsupported(s->inputs[j].expr, "an asm input of " + typeName(in) + " tied to an output of " + typeName(out));
    if (outBits == inBits)
      continue;
    bool smallerMentioned = (mentioned(outs.size() + j) && inBits < outBits) || (mentioned(i) && outBits < inBits);
    if (!smallerMentioned && outs[i].allowsRegister)
      continue;
    std::optional<ConstValue> constant = foldConst(s->inputs[j].expr);
    bool pointers = plain(out)->kind == TyKind::Pointer || plain(in)->kind == TyKind::Pointer;
    if (!floating(out) && !pointers && !mentioned(outs.size() + j) && constant && constant->kind == ConstValue::Kind::Int)
    {
      convertedToOutput[j] = true;
      inTypes[j] = plain(out);
      continue;
    }
    fail(s->inputs[j].expr,
         "unsupported inline asm: input with type '" + typeName(in) + "' matching output with type '" + typeName(out) + "'");
  }

  // The clobbers, as clang writes them, and the target's own (x86-64's direction flag, x87's status word and the
  // flags: clang's getClobbers).
  std::string clobbers;
  bool readOnly = true, readNone = true;
  std::vector<std::string> operandRegisters;
  for (size_t k = 0; k < outs.size() + ins.size(); ++k)
    if (std::string r = constraintRegister(k < outs.size() ? outs[k].written : ins[k - outs.size()].written, arm64); !r.empty())
      operandRegisters.push_back(r);
  for (LiteralExpr* l : s->clobbers)
  {
    std::string name = text(l), written;
    if (name == "memory" || name == "cc")
    {
      written = name;
      if (name == "memory")
        readOnly = readNone = false;
    }
    else if (name == "unwind")
      unsupported(l, "the asm clobber \"unwind\"");
    else
    {
      auto r = clobberedRegister(name, arm64);
      if (!r)
        fail(l, "unknown register name '" + name + "' in asm");
      if (std::find(operandRegisters.begin(), operandRegisters.end(), r->second) != operandRegisters.end())
        fail(l, "asm-specifier for input or output variable conflicts with asm clobber list");
      written = r->first;
    }
    append(clobbers, ",~{", written, "}");
  }
  if (!arm64)
    clobbers += ",~{dirflag},~{fpsr},~{flags}";

  // The outputs: in a register the asm's results, stored after it; in memory their addresses (`=*m`). A `+` output
  // is an input too, after the others (tied to its output by number in a register).
  std::string constraints, inOutConstraints;
  std::vector<std::string> args, inOutArgs, resultTypes;
  struct RegisterOutput
  {
    std::string address, type;
    const Ty* object;
  };
  std::vector<RegisterOutput> registerOutputs;
  auto memoryType = [&](const Ty* t) { return plain(t)->kind == TyKind::Bool ? std::string("i8") : llType(plain(t), s); };
  auto separate = [](std::string& list) { if (!list.empty()) list += ','; };
  for (size_t i = 0; i < outs.size(); ++i)
  {
    const AsmConstraint& c = outs[i];
    Expr* e = s->outputs[i].expr;
    std::string simplified = simplifiedConstraint(c.written, 1, arm64, outNames);
    std::string address = lvalue(e);
    separate(constraints);
    if (!c.allowsMemory)
    {
      append(constraints, "=", simplified);
      std::string type = memoryType(outTypes[i]), result = type;
      // (tied to a larger input: the larger, which the store truncates)
      for (size_t j = 0; j < ins.size(); ++j)
        if (ins[j].tied == int(i))
        {
          if (bits(outTypes[i]) < bits(inTypes[j]))
            result = llType(plain(inTypes[j]), s);
          break;
        }
      resultTypes.push_back(result);
      registerOutputs.push_back({address, type, outTypes[i]});
    }
    else
    {
      append(constraints, "=*", simplified);
      args.push_back("ptr elementtype(" + memoryType(outTypes[i]) + ") " + address);
      readOnly = readNone = false;
    }
    if (c.readWrite)
    {
      inOutConstraints += ',';
      if (c.allowsRegister || !c.allowsMemory)
        inOutArgs.push_back(llType(plain(outTypes[i]), s) + " " + load(address, outTypes[i], e).text);
      else
      {
        inOutConstraints += '*';
        inOutArgs.push_back("ptr elementtype(" + memoryType(outTypes[i]) + ") " + address);
      }
      inOutConstraints += c.allowsRegister ? std::to_string(i) : simplified;
    }
  }

  // The inputs: a constant where the constraint takes nothing else, a value in a register, else an address.
  for (size_t j = 0; j < ins.size(); ++j)
  {
    const AsmConstraint& c = ins[j];
    Expr* e = s->inputs[j].expr;
    if (c.allowsMemory)
      readNone = false;
    separate(constraints);
    std::string simplified = simplifiedConstraint(c.written, 0, arm64, outNames);
    const Ty* t = plain(inTypes[j]);
    if (!c.allowsRegister && !c.allowsMemory)
    {
      std::optional<ConstValue> v = foldConst(e);
      if (!v || v->kind != ConstValue::Kind::Int || !t->isIntegral())
        fail(e, "an asm input of constraint '" + c.written + "' is an integer constant: the instruction holds it");
      int64_t value = v->i;
      unsigned width = unsigned(bits(t));
      if (t->kind == TyKind::Bool)
        value = value != 0;
      else if (width < 64)
        value = int64_t(uint64_t(value) << (64 - width)) >> (64 - width); // (as the type holds it, signed: LLVM's text)
      // (x86's L: clang's 0xffffffff is a 32-bit one, -1 as the type holds it)
      if (c.immediate && (c.byteMask ? value < INT32_MIN || value > INT32_MAX || (value != 0xff && value != 0xffff && value != -1)
                                     : value < c.low || value > c.high))
        fail(e, "value '" + std::to_string(v->i) + "' out of range for constraint '" + c.written + "'");
      std::string constant = t->kind == TyKind::Bool ? std::string(value ? "true" : "false") : std::to_string(value);
      args.push_back(llType(t, s) + " " + constant);
    }
    else if (c.allowsRegister)
    {
      Value v = rvalue(e);
      if (convertedToOutput[j])
        v = convert(v, t, e, true);
      std::string type = llType(plain(v.ty), s), arg = v.text;
      if (c.tied >= 0 && bits(outTypes[size_t(c.tied)]) > bits(v.ty))
      {
        // (extended to the output's size: clang's zext, the top bits GCC leaves undefined)
        const Ty* out = plain(outTypes[size_t(c.tied)]);
        std::string to = out->kind == TyKind::Pointer ? "i64" : llType(out, s), wide = newTemp();
        append(fn, "  ", wide, " = ", (floating(out) ? "fpext " : "zext "), type, " ", arg, " to ", to, "\n");
        type = to;
        arg = wide;
      }
      args.push_back(type + " " + arg);
    }
    else
    {
      constraints += '*';
      args.push_back("ptr elementtype(" + memoryType(t) + ") " + lvalue(e));
    }
    constraints += simplified;
  }
  append(constraints, inOutConstraints, clobbers);
  if (constraints.starts_with(","))
    constraints.erase(0, 1); // (no operands: the clobbers alone)
  args.insert(args.end(), inOutArgs.begin(), inOutArgs.end());

  // The call: a side effect where the statement is volatile or has no outputs, else what it reads (clang's readnone
  // and readonly).
  std::string asmText;
  for (const AsmPiece& p : pieces)
    asmText += p.operand < 0 ? p.text
               : p.modifier ? "${" + std::to_string(p.operand) + ":" + p.modifier + "}"
                            : "$" + std::to_string(p.operand);
  std::string resultType = resultTypes.empty() ? "void" : resultTypes.size() == 1 ? resultTypes[0] : "{ ";
  for (size_t k = 0; resultTypes.size() > 1 && k < resultTypes.size(); ++k)
    append(resultType, resultTypes[k], (k + 1 < resultTypes.size() ? ", " : " }"));
  bool sideEffect = s->isVolatile || outs.empty();
  std::string call = "call " + resultType + " asm " + (sideEffect ? "sideeffect " : "") + "\"" + irStringText(asmText) +
                     "\", \"" + irStringText(constraints) + "\"(";
  for (size_t k = 0; k < args.size(); ++k)
    append(call, (k ? ", " : ""), args[k]);
  call += ") nounwind";
  if (!sideEffect && (readNone || readOnly))
    call += readNone ? " memory(none)" : " memory(read)";
  std::string result;
  if (resultTypes.empty())
    append(fn, "  ", call, "\n");
  else
  {
    result = newTemp();
    append(fn, "  ", result, " = ", call, "\n");
  }

  // The register outputs stored, each converted from the asm's result to its type (clang's EmitAsmStores).
  for (size_t k = 0; k < registerOutputs.size(); ++k)
  {
    const RegisterOutput& o = registerOutputs[k];
    std::string value = result;
    if (resultTypes.size() > 1)
    {
      value = newTemp();
      append(fn, "  ", value, " = extractvalue ", resultType, " ", result, ", ", decimal(k), "\n");
    }
    std::string from = resultTypes[k];
    auto step = [&](const std::string& op, const std::string& to)
    {
      std::string next = newTemp();
      append(fn, "  ", next, " = ", op, " ", from, " ", value, " to ", to, "\n");
      value = next;
      from = to;
    };
    if (from != o.type)
    {
      if (from == "ptr")
        step("ptrtoint", "i64");
      if (o.type == "float" || o.type == "double")
        step("fptrunc", o.type);
      else if (o.type == "ptr")
      {
        if (from != "i64")
          step("trunc", "i64");
        step("inttoptr", "ptr");
      }
      else if (from != o.type)
        step("trunc", o.type);
    }
    fn += std::string("  store ") + (o.object->isVolatile ? "volatile " : "") + o.type + " " + value + ", ptr " + o.address +
          alignedAccess(o.address, o.object, s) + "\n";
  }
  destroyTemps();
}
