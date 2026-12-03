// kpp's reader of the IR text its code generator writes (irreader.hpp; docs/codegen-speed.md, "kpp's reader of its IR").
//
// LLVM's parser (LLParser, llvm::parseIR) turns IR text into a module through LLVM's API, and the module it makes
// is not only what the text says: every value's list of uses is in the order the parser's calls made the uses (a
// forward reference's uses reversed when it is replaced), and the back end follows those lists (the always-inliner
// visits a function's calls in that order, and with it the object's layout). So this reader makes the module with
// the same calls of LLVM's API, in the same order and with the same arguments, as LLParser 19.1.7 makes for the text
// kpp writes: a forward reference is the same placeholder made at the same point and replaced at the same point, a
// function gets its personality, prefix and prologue set as LLParser sets them (each call moves a use of `ptr null`),
// the end of the module is LLParser's (intrinsics declared for undeclared calls, LLVM's upgrades). What it does its
// own way is what no use and nothing in the module depends on: it lexes the text itself (no token stream, no
// std::string per name) and keeps its own tables of names (numbered metadata in a vector, not a std::map).
//
// It reads what kpp writes and errs on the rest, naming it: a construct kpp never writes is "not read" (and
// KPP_IR_READER=llvm reads that module with LLVM's parser), never read differently. KPP_IR_READER=check reads each
// module both ways and compares them, printed with their use lists (backend.cpp).
#include "irreader.hpp"

#ifdef KPP_WITH_LLVM

#include "NameHash.hpp"
#include "llvm/ADT/APFloat.h"
#include "llvm/ADT/APSInt.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/BinaryFormat/Dwarf.h"
#include "llvm/IR/Attributes.h"
#include "llvm/IR/AutoUpgrade.h"
#include "llvm/IR/Comdat.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/DataLayout.h"
#include "llvm/IR/DebugInfoMetadata.h"
#include "llvm/IR/DebugProgramInstruction.h"
#include "llvm/IR/DerivedTypes.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/GlobalAlias.h"
#include "llvm/IR/GlobalVariable.h"
#include "llvm/IR/InlineAsm.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/Intrinsics.h"
#include "llvm/IR/LLVMContext.h"
#include "llvm/IR/Metadata.h"
#include "llvm/IR/Module.h"
#include "llvm/IR/Operator.h"
#include "llvm/IR/TrackingMDRef.h"
#include "llvm/Support/Allocator.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Support/Error.h"
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>

// LLVM's options for the form of debug information, which its parser reads at the end of a module (LLParser.cpp
// declares them so).
extern llvm::cl::opt<bool> UseNewDbgInfoFormat;
extern llvm::cl::opt<llvm::cl::boolOrDefault> PreserveInputDbgFormat;

namespace
{
  // What is wrong with the text, and where.
  struct ReadError
  {
    const char* at;
    std::string message;
  };

  // A table of names in the text (or in the reader's arena) to entries: open addressing with NameHash. clear() is a
  // new generation, so a function's table is emptied in no time.
  template<typename Entry>
  class NameTable
  {
  public:
    Entry* find(std::string_view name, uint64_t hash)
    {
      if (slots.empty())
        return nullptr;
      for (size_t i = size_t(hash) & mask;; i = (i + 1) & mask)
      {
        Slot& slot = slots[i];
        if (slot.generation != generation)
          return nullptr;
        if (slot.hash == hash && slot.length == name.size() && memcmp(slot.name, name.data(), name.size()) == 0)
          return &slot.entry;
      }
    }

    // The entry of `name`; a new one (value-initialized) when it had none, which `made` says.
    Entry& insert(std::string_view name, uint64_t hash, bool& made)
    {
      if ((count + 1) * 4 > slots.size() * 3)
        grow();
      for (size_t i = size_t(hash) & mask;; i = (i + 1) & mask)
      {
        Slot& slot = slots[i];
        if (slot.generation != generation)
        {
          slot.name = name.data();
          slot.length = uint32_t(name.size());
          slot.hash = hash;
          slot.generation = generation;
          slot.entry = Entry();
          count++;
          made = true;
          return slot.entry;
        }
        if (slot.hash == hash && slot.length == name.size() && memcmp(slot.name, name.data(), name.size()) == 0)
        {
          made = false;
          return slot.entry;
        }
      }
    }

    void clear()
    {
      count = 0;
      if (++generation != 0)
        return;
      for (Slot& slot : slots)
        slot.generation = 0;
      generation = 1;
    }

    // Every entry, with its name.
    template<typename Visit>
    void forEach(Visit visit)
    {
      for (Slot& slot : slots)
        if (slot.generation == generation)
          visit(std::string_view(slot.name, slot.length), slot.entry);
    }

  private:
    struct Slot
    {
      const char* name = nullptr;
      uint32_t length = 0;
      uint32_t generation = 0;
      uint64_t hash = 0;
      Entry entry{};
    };

    void grow()
    {
      std::vector<Slot> old = std::move(slots);
      slots.assign(old.empty() ? 64 : old.size() * 2, Slot());
      mask = slots.size() - 1;
      uint32_t oldGeneration = generation;
      generation = 1;
      for (Slot& slot : old)
        if (slot.generation == oldGeneration)
          for (size_t i = size_t(slot.hash) & mask;; i = (i + 1) & mask)
            if (slots[i].generation != generation)
            {
              slots[i] = std::move(slot);
              slots[i].generation = generation;
              break;
            }
    }

    std::vector<Slot> slots;
    size_t mask = 0;
    size_t count = 0;
    uint32_t generation = 1;
  };

  uint64_t hashOf(std::string_view name) { return NameHash::hash(name.data(), name.size()); }
  bool isWordChar(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'; }
  bool isDigit(char c) { return c >= '0' && c <= '9'; }
  // A character of an unquoted name after a sigil (LLLexer's ReadVarName) or of a label.
  bool isNameChar(char c) { return isWordChar(c) || c == '-' || c == '$' || c == '.'; }
  bool isHexDigit(char c) { return isDigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
  unsigned hexValue(char c) { return isDigit(c) ? unsigned(c - '0') : unsigned((c | 0x20) - 'a' + 10); }

  // A name after its sigil (`@`, `%`, `$`, `!`): its text (unescaped when it was quoted), or its number (%7, @3).
  struct Name
  {
    std::string_view text;
    uint64_t hash = 0;
    int64_t number = -1;
  };

  // What an instruction's parser returns besides the instruction (LLParser's InstNormal and InstExtraComma): whether
  // it took the comma before the metadata attachments that follow.
  enum class Ending
  {
    Normal,
    ExtraComma,
  };

  // An argument of a call or of a function's header, before its function type is known.
  struct Parameter
  {
    const char* at;
    llvm::Type* type;
    llvm::Value* value; // (a call's)
    llvm::AttributeSet attributes;
    Name name;          // (a header's)
  };

  // A call's callee before its function type is known (LLParser parses it before the arguments and converts it after
  // them): kpp's calls name a global, a local, an inline asm or null.
  struct Callee
  {
    enum class Kind
    {
      Global,
      Local,
      InlineAsm,
      Null, // (`null`: a call of a null function pointer, which kpp writes where a template's is one)
    };

    const char* at = nullptr;
    Kind kind = Kind::Global;
    Name name;
    std::string assembly;
    std::string constraints;
    unsigned asmFlags = 0; // (sideeffect 1, alignstack 2, inteldialect 4, unwind 8)
  };
  bool isAlpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
  // The first character of an unquoted name after a sigil (LLLexer's ReadVarName).
  bool isNameStart(char c) { return isAlpha(c) || c == '-' || c == '$' || c == '.' || c == '_'; }
  // The first character of a metadata name after its '!' (LLLexer's LexExclaim), and the others.
  bool isMetadataNameStart(char c) { return isNameStart(c) || c == '\\'; }
  bool isMetadataNameChar(char c) { return isMetadataNameStart(c) || isDigit(c); }

  // An integer as LLLexer reads one (its APSInt token): its text, and its magnitude when it has at most 18 digits (the
  // APSInt itself is made of the text where it is needed).
  struct Integer
  {
    const char* at = nullptr;
    std::string_view text; // (with its '-')
    bool negative = false; // written with a '-' ("-0" too): LLLexer's APSInt is signed
    bool small = false;
    uint64_t magnitude = 0;

    llvm::APSInt apsInt() const { return llvm::APSInt(llvm::StringRef(text.data(), text.size())); }
  };

  class Reader
  {
  public:
    Reader(std::string_view text, llvm::Module& module)
      : start(text.data())
      , p(text.data())
      , end(text.data() + text.size())
      , module(module)
      , context(module.getContext())
    {
    }

    ~Reader() { abandonFunction(); }

    void read();

    // "line:column" of `at`.
    std::string where(const char* at) const
    {
      if (at < start || at > end)
        return "?";
      size_t line = 1 + size_t(std::count(start, at, '\n'));
      const char* lineStart = at;
      while (lineStart > start && lineStart[-1] != '\n')
        lineStart--;
      return std::to_string(line) + ":" + std::to_string(at - lineStart + 1);
    }

  private:
    [[noreturn]] void fail(const char* at, const std::string& message) { throw ReadError{at, message}; }

    // A construct of IR text that kpp does not write.
    [[noreturn]] void notRead(const char* at, std::string_view what)
    {
      throw ReadError{at, std::string(what) +
                            ": kpp's IR reader does not read it (KPP_IR_READER=llvm reads this module with LLVM's parser)"};
    }

    // Lexing, as LLLexer does it, where kpp's text has it.

    // Skips whitespace and comments (a 0 before the text's end is whitespace, as LLLexer's getNextChar has it).
    void skip()
    {
      for (;;)
      {
        char c = *p;
        if (c == ' ' || c == '\n' || c == '\t' || c == '\r' || (c == 0 && p != end))
          p++;
        else if (c == ';')
          while (p != end && *p != '\n' && *p != '\r')
            p++;
        else
          return;
      }
    }

    char peek()
    {
      skip();
      return *p;
    }

    bool eat(char c)
    {
      skip();
      if (*p != c)
        return false;
      p++;
      return true;
    }

    void need(char c, const char* message)
    {
      if (!eat(c))
        fail(p, message);
    }

    // The keyword at p (LLLexer's: letters, digits and '_', from a letter or '_'), or empty. Empty too where the word
    // goes on with a name's other characters ('-', '$', '.') or a ':': LLLexer reads that as a label, or as a keyword and
    // more tokens, which kpp does not write where a keyword is read.
    std::string_view peekWord()
    {
      skip();
      const char* q = p;
      if (!isAlpha(*q) && *q != '_')
        return {};
      do
        q++;
      while (isWordChar(*q));
      if (*q == '-' || *q == '$' || *q == '.' || *q == ':')
        return {};
      return std::string_view(p, size_t(q - p));
    }

    bool eatWord(std::string_view word)
    {
      std::string_view next = peekWord();
      if (next != word)
        return false;
      p += next.size();
      return true;
    }

    void needWord(std::string_view word, const char* message)
    {
      if (!eatWord(word))
        fail(p, message);
    }

    // The keyword at p, taken (empty where there is none).
    std::string_view takeWord()
    {
      std::string_view word = peekWord();
      p += word.size();
      return word;
    }

    // `raw` with LLLexer's escapes undone (UnEscapeLexed: `\\` is `\`, and `\` before two hex digits is that byte):
    // `raw` itself when it has no `\`, else a copy in the arena.
    std::string_view unescape(std::string_view raw)
    {
      const char* backslash = static_cast<const char*>(memchr(raw.data(), '\\', raw.size()));
      if (!backslash)
        return raw;
      char* out = static_cast<char*>(arena.Allocate(raw.size(), 1));
      size_t length = 0;
      const char* in = raw.data();
      const char* inEnd = in + raw.size();
      while (in != inEnd)
        if (in[0] == '\\' && in < inEnd - 1 && in[1] == '\\')
        {
          out[length++] = '\\';
          in += 2;
        }
        else if (in[0] == '\\' && in < inEnd - 2 && isHexDigit(in[1]) && isHexDigit(in[2]))
        {
          out[length++] = char(hexValue(in[1]) * 16 + hexValue(in[2]));
          in += 3;
        }
        else
          out[length++] = *in++;
      return std::string_view(out, length);
    }

    // The name after the sigil at p (LLLexer's LexVar): `"text"` (unescaped), a name, or a number.
    Name readName()
    {
      const char* sigil = p++;
      Name name;
      if (*p == '"')
      {
        const char* from = ++p;
        const char* close = static_cast<const char*>(memchr(p, '"', size_t(end - p)));
        if (!close)
          fail(sigil, "end of file in a quoted name");
        p = close + 1;
        name.text = unescape(std::string_view(from, size_t(close - from)));
        if (memchr(name.text.data(), 0, name.text.size()))
          fail(sigil, "Null bytes are not allowed in names");
      }
      else if (isNameStart(*p))
      {
        const char* from = p;
        do
          p++;
        while (isNameChar(*p));
        name.text = std::string_view(from, size_t(p - from));
      }
      else if (isDigit(*p))
      {
        uint64_t number = 0;
        do
        {
          number = number * 10 + unsigned(*p++ - '0');
          if (number > UINT32_MAX)
            fail(sigil, "invalid value number (too large)!");
        } while (isDigit(*p));
        name.number = int64_t(number);
        return name;
      }
      else
        fail(sigil, std::string("expected a name after '") + *sigil + "'");
      name.hash = hashOf(name.text);
      return name;
    }

    // A string constant (LLLexer's LexQuote, unescaped), which a ':' does not follow (that is a label).
    std::string_view readString(const char* message = "expected string constant")
    {
      if (peek() != '"')
        fail(p, message);
      const char* at = p;
      const char* close = static_cast<const char*>(memchr(p + 1, '"', size_t(end - p - 1)));
      if (!close)
        fail(at, "end of file in string constant");
      p = close + 1;
      if (*p == ':')
        fail(at, message);
      return unescape(std::string_view(at + 1, size_t(close - at - 1)));
    }

    // Whether p is at a number (a digit, or a '-' and a digit) after skip().
    bool atNumber() { return isDigit(*p) || (*p == '-' && isDigit(p[1])); }

    // The end of the number at p (LLLexer's LexDigitOrNegative), and whether it is a floating point value. Fails where
    // LLLexer reads a label ("12:", "1x:").
    const char* scanNumber(bool& isFloat)
    {
      const char* q = p;
      if (*q == '-')
        q++;
      while (isDigit(*q))
        q++;
      if (*q == ':' || isNameChar(*q))
      {
        const char* r = q;
        while (isNameChar(*r))
          r++;
        if (*r == ':')
          fail(p, "expected a number here, not a label");
      }
      isFloat = true;
      if (*q == '.')
      {
        q++;
        while (isDigit(*q))
          q++;
        if ((*q == 'e' || *q == 'E') && (isDigit(q[1]) || ((q[1] == '-' || q[1] == '+') && isDigit(q[2]))))
        {
          q += 2;
          while (isDigit(*q))
            q++;
        }
        return q;
      }
      if (p[0] == '0' && p[1] == 'x')
      {
        q = p + 2;
        if ((*q >= 'K' && *q <= 'M') || *q == 'H' || *q == 'R')
          q++;
        if (!isHexDigit(*q))
          fail(p, "expected a hexadecimal floating point value");
        while (isHexDigit(*q))
          q++;
        return q;
      }
      isFloat = false;
      return q;
    }

    // The integer at p (LLLexer's APSInt).
    Integer readInteger(const char* message = "expected integer")
    {
      skip();
      if (!atNumber())
        fail(p, message);
      bool isFloat = false;
      const char* numberEnd = scanNumber(isFloat);
      if (isFloat)
        fail(p, message);
      Integer integer;
      integer.at = p;
      integer.text = std::string_view(p, size_t(numberEnd - p));
      integer.negative = *p == '-';
      const char* digits = p + (integer.negative ? 1 : 0);
      if (numberEnd - digits <= 18)
      {
        integer.small = true;
        for (const char* d = digits; d != numberEnd; d++)
          integer.magnitude = integer.magnitude * 10 + unsigned(*d - '0');
      }
      p = numberEnd;
      return integer;
    }

    // An unsigned integer's value, at most `limit` (LLParser's parseUInt32 and parseUInt64: getLimitedValue).
    uint64_t limitedValue(const Integer& integer, uint64_t limit)
    {
      if (integer.negative)
        fail(integer.at, "expected integer");
      if (integer.small)
        return std::min(integer.magnitude, limit);
      return integer.apsInt().getLimitedValue(limit);
    }

    uint32_t readUInt32()
    {
      Integer integer = readInteger();
      uint64_t value = limitedValue(integer, uint64_t(UINT32_MAX) + 1);
      if (value > UINT32_MAX)
        fail(integer.at, "expected 32-bit integer (too large)");
      return uint32_t(value);
    }

    uint64_t readUInt64() { return limitedValue(readInteger(), UINT64_MAX); }

    // The constant of an integer of `type` (convertValIDToValue: the APSInt extended or truncated to its width).
    llvm::ConstantInt* integerConstant(const Integer& integer, llvm::IntegerType* type)
    {
      unsigned width = type->getBitWidth();
      if (!integer.small)
        return llvm::ConstantInt::get(context, integer.apsInt().extOrTrunc(width));
      uint64_t value = integer.negative ? uint64_t(0) - integer.magnitude : integer.magnitude;
      if (width > 64)
        return llvm::ConstantInt::get(context, llvm::APInt(width, value, integer.negative));
      if (width < 64)
        value &= (uint64_t(1) << width) - 1;
      return llvm::ConstantInt::get(context, llvm::APInt(width, value));
    }

    // The floating point value at p (LLLexer's FPVal): a decimal one as a double, or a hexadecimal one of its type's
    // bits (0x: a double's, 0xK x87's, 0xL IEEE quad's, 0xM PowerPC's double double, 0xH half's, 0xR bfloat's).
    llvm::APFloat readFloat()
    {
      bool isFloat = false;
      const char* numberEnd = scanNumber(isFloat);
      const char* from = p;
      p = numberEnd;
      if (from[0] != '0' || from[1] != 'x')
        return llvm::APFloat(llvm::APFloat::IEEEdouble(), llvm::StringRef(from, size_t(numberEnd - from)));
      char kind = 'J';
      const char* digits = from + 2;
      if ((*digits >= 'K' && *digits <= 'M') || *digits == 'H' || *digits == 'R')
        kind = *digits++;
      if (kind != 'J' && kind != 'H' && kind != 'R')
        notRead(from, "a hexadecimal x87, IEEE quad or PowerPC double double value");
      uint64_t bits = 0;
      for (const char* d = digits; d != numberEnd; d++)
      {
        uint64_t old = bits;
        bits = bits * 16 + hexValue(*d);
        if (bits < old)
          fail(from, "constant bigger than 64 bits detected!");
      }
      if (kind == 'H')
        return llvm::APFloat(llvm::APFloat::IEEEhalf(), llvm::APInt(16, bits));
      if (kind == 'R')
        return llvm::APFloat(llvm::APFloat::BFloat(), llvm::APInt(16, bits));
      return llvm::APFloat(llvm::APFloat::IEEEdouble(), llvm::APInt(64, bits));
    }

    // Types (LLParser's parseType).

    // The type at p. Void only where allowVoid says so (a function's result).
    llvm::Type* readType(bool allowVoid = false, const char* message = "expected type")
    {
      skip();
      const char* at = p;
      llvm::Type* type = nullptr;
      switch (*p)
      {
        case 'i':
          if (isDigit(p[1]))
          {
            const char* q = p + 1;
            uint64_t bits = 0;
            while (isDigit(*q))
            {
              bits = bits * 10 + unsigned(*q++ - '0');
              if (bits > llvm::IntegerType::MAX_INT_BITS)
                fail(at, "bitwidth for integer type out of range!");
            }
            if (isNameChar(*q) || *q == ':')
              fail(at, message);
            if (bits < llvm::IntegerType::MIN_INT_BITS)
              fail(at, "bitwidth for integer type out of range!");
            p = q;
            type = llvm::IntegerType::get(context, unsigned(bits));
          }
          break;
        case '%':
        {
          Name name = readName();
          if (name.number >= 0)
            notRead(at, "a numbered type");
          bool made = false;
          TypeEntry& entry = types.insert(name.text, name.hash, made);
          if (made)
          {
            entry.type = llvm::StructType::create(context, llvm::StringRef(name.text.data(), name.text.size()));
            entry.forwardAt = at;
          }
          type = entry.type;
          break;
        }
        case '{':
          p++;
          type = llvm::StructType::get(context, readStructBody(), false);
          break;
        case '<':
          p++;
          if (eat('{'))
          {
            type = llvm::StructType::get(context, readStructBody(), true);
            need('>', "expected '>' at end of packed struct");
          }
          else
            type = readArrayOrVector(true);
          break;
        case '[':
          p++;
          type = readArrayOrVector(false);
          break;
        default:
          break;
      }
      if (!type)
      {
        std::string_view word = takeWord();
        if (word == "ptr")
        {
          type = llvm::PointerType::get(context, readOptionalAddressSpace(0));
          if (peek() == '*')
            fail(p, "ptr* is invalid - use ptr instead");
        }
        else if (word == "void")
          type = llvm::Type::getVoidTy(context);
        else if (word == "float")
          type = llvm::Type::getFloatTy(context);
        else if (word == "double")
          type = llvm::Type::getDoubleTy(context);
        else if (word == "label")
          type = llvm::Type::getLabelTy(context);
        else if (word == "metadata")
          type = llvm::Type::getMetadataTy(context);
        else if (word == "token")
          type = llvm::Type::getTokenTy(context);
        else if (word == "half")
          type = llvm::Type::getHalfTy(context);
        else if (word == "bfloat")
          type = llvm::Type::getBFloatTy(context);
        else if (word == "x86_fp80")
          type = llvm::Type::getX86_FP80Ty(context);
        else if (word == "fp128")
          type = llvm::Type::getFP128Ty(context);
        else if (word == "ppc_fp128")
          type = llvm::Type::getPPC_FP128Ty(context);
        else if (word == "x86_amx")
          type = llvm::Type::getX86_AMXTy(context);
        else if (word == "target" || word == "x86_mmx")
          notRead(at, "a " + std::string(word) + " type");
        else
        {
          p = at;
          fail(at, message);
        }
      }
      // The type's suffixes: a function type's arguments. (A typed pointer's '*' and 'addrspace(N)*' are not read.)
      for (;;)
      {
        char c = peek();
        if (c == '(')
          type = readFunctionType(type);
        else if (c == '*' || (c == 'a' && peekWord() == "addrspace"))
          notRead(p, "a typed pointer");
        else
          break;
      }
      if (!allowVoid && type->isVoidTy())
        fail(at, "void type only allowed for function results");
      return type;
    }

    // A struct's element types, after its '{' (parseStructBody).
    llvm::SmallVector<llvm::Type*, 8> readStructBody()
    {
      llvm::SmallVector<llvm::Type*, 8> elements;
      if (eat('}'))
        return elements;
      do
      {
        skip();
        const char* at = p;
        llvm::Type* element = readType();
        if (!llvm::StructType::isValidElementType(element))
          fail(at, "invalid element type for struct");
        elements.push_back(element);
      } while (eat(','));
      need('}', "expected '}' at end of struct");
      return elements;
    }

    // An array's or a vector's type, after its '[' or '<' (parseArrayVectorType).
    llvm::Type* readArrayOrVector(bool isVector)
    {
      bool scalable = false;
      if (isVector && eatWord("vscale"))
      {
        needWord("x", "expected 'x' after vscale");
        scalable = true;
      }
      Integer count = readInteger("expected number in address space");
      if (count.negative || (!count.small && count.apsInt().getBitWidth() > 64))
        fail(count.at, "expected number in address space");
      uint64_t size = count.small ? count.magnitude : count.apsInt().getZExtValue();
      needWord("x", "expected 'x' after element count");
      skip();
      const char* at = p;
      llvm::Type* element = readType();
      need(isVector ? '>' : ']', "expected end of sequential type");
      if (!isVector)
      {
        if (!llvm::ArrayType::isValidElementType(element))
          fail(at, "invalid array element type");
        return llvm::ArrayType::get(element, size);
      }
      if (size == 0)
        fail(count.at, "zero element vector is illegal");
      if (unsigned(size) != size)
        fail(count.at, "size too large for vector");
      if (!llvm::VectorType::isValidElementType(element))
        fail(at, "invalid vector element type");
      return llvm::VectorType::get(element, unsigned(size), scalable);
    }

    // A function type of result `result`, at its '(' (parseFunctionType: an argument list without names and
    // attributes).
    llvm::Type* readFunctionType(llvm::Type* result)
    {
      if (!llvm::FunctionType::isValidReturnType(result))
        fail(p, "invalid function return type");
      p++;
      llvm::SmallVector<llvm::Type*, 16> arguments;
      bool isVarArg = false;
      if (!eat(')'))
      {
        do
        {
          skip();
          if (p[0] == '.' && p[1] == '.' && p[2] == '.')
          {
            p += 3;
            isVarArg = true;
            break;
          }
          const char* at = p;
          llvm::Type* argument = readType();
          llvm::AttrBuilder attributes(context);
          readParameterAttributes(attributes, true);
          if (argument->isVoidTy())
            fail(at, "argument can not have void type");
          if (peek() == '%')
            fail(at, "argument name invalid in function type");
          if (!argument->isFirstClassType())
            fail(at, "invalid type for function argument");
          if (attributes.hasAttributes())
            fail(at, "argument attributes invalid in function type");
          arguments.push_back(argument);
        } while (eat(','));
        need(')', "expected ')' at end of argument list");
      }
      return llvm::FunctionType::get(result, arguments, isVarArg);
    }

    // `addrspace(N)`, or `default` (parseOptionalAddrSpace; kpp writes no symbolic address space).
    unsigned readOptionalAddressSpace(unsigned defaultSpace)
    {
      if (!eatWord("addrspace"))
        return defaultSpace;
      need('(', "expected '(' in address space");
      if (peek() == '"')
        notRead(p, "a symbolic address space");
      Integer integer = readInteger("expected integer or string constant");
      uint64_t space = limitedValue(integer, uint64_t(UINT32_MAX) + 1);
      if (space > UINT32_MAX)
        fail(integer.at, "expected 32-bit integer (too large)");
      if (space >= (uint64_t(1) << 24))
        fail(integer.at, "invalid address space, must be a 24-bit integer");
      need(')', "expected ')' in address space");
      return unsigned(space);
    }

    // Attributes (LLParser's parseEnumAttribute, parseFnAttributeValuePairs, parseOptionalParamOrReturnAttrs).

    // The attribute the keyword at p names (Attribute::None where it names none), and the keyword.
    llvm::Attribute::AttrKind peekAttribute(std::string_view& word)
    {
      word = peekWord();
      if (word.empty())
        return llvm::Attribute::None;
      return llvm::Attribute::getAttrKindFromName(llvm::StringRef(word.data(), word.size()));
    }

    // `"key"` or `"key"="value"` (parseStringAttribute).
    void readStringAttribute(llvm::AttrBuilder& builder)
    {
      std::string_view key = readString();
      std::string_view value;
      if (eat('='))
        value = readString();
      builder.addAttribute(llvm::StringRef(key.data(), key.size()), llvm::StringRef(value.data(), value.size()));
    }

    // `align N`, `align(N)` (parens where allowParens says), after skip() at `align` (parseOptionalAlignment).
    llvm::Align readAlignment(bool allowParens)
    {
      p += 5;
      skip();
      const char* at = p;
      bool parens = allowParens && eat('(');
      uint64_t value = readUInt64();
      if (parens && !eat(')'))
        fail(p, "expected ')'");
      if (!llvm::isPowerOf2_64(value))
        fail(at, "alignment is not a power of two");
      if (value > llvm::Value::MaximumAlignment)
        fail(at, "huge alignments are not supported yet");
      return llvm::Align(value);
    }

    // The attribute of kind `kind`, at its keyword `word`, with its arguments (parseEnumAttribute).
    void readEnumAttribute(llvm::Attribute::AttrKind kind, std::string_view word, llvm::AttrBuilder& builder, bool inGroup)
    {
      const char* at = p;
      if (llvm::Attribute::isTypeAttrKind(kind))
      {
        p += word.size();
        if (!eat('('))
          fail(p, "expected '('");
        llvm::Type* type = readType();
        if (!eat(')'))
          fail(p, "expected ')'");
        builder.addTypeAttr(kind, type);
        return;
      }
      switch (kind)
      {
        case llvm::Attribute::Alignment:
          if (inGroup)
          {
            p += word.size();
            need('=', "expected '=' here");
            uint32_t value = readUInt32();
            if (!llvm::isPowerOf2_32(value))
              notRead(at, "an attribute group's alignment that is not a power of two");
            builder.addAlignmentAttr(llvm::Align(value));
          }
          else
            builder.addAlignmentAttr(readAlignment(true));
          return;
        case llvm::Attribute::StackAlignment:
        {
          p += word.size();
          uint32_t value = 0;
          if (inGroup)
          {
            need('=', "expected '=' here");
            value = readUInt32();
          }
          else
          {
            need('(', "expected '('");
            skip();
            const char* valueAt = p;
            value = readUInt32();
            need(')', "expected ')'");
            if (!llvm::isPowerOf2_32(value))
              fail(valueAt, "stack alignment is not a power of two");
          }
          builder.addStackAlignmentAttr(value);
          return;
        }
        case llvm::Attribute::Dereferenceable:
        case llvm::Attribute::DereferenceableOrNull:
        {
          p += word.size();
          if (!eat('('))
            fail(p, "expected '('");
          skip();
          const char* bytesAt = p;
          uint64_t bytes = readUInt64();
          if (!eat(')'))
            fail(p, "expected ')'");
          if (!bytes)
            fail(bytesAt, "dereferenceable bytes must be non-zero");
          if (kind == llvm::Attribute::Dereferenceable)
            builder.addDereferenceableAttr(bytes);
          else
            builder.addDereferenceableOrNullAttr(bytes);
          return;
        }
        case llvm::Attribute::UWTable:
        {
          p += word.size();
          llvm::UWTableKind tableKind = llvm::UWTableKind::Default;
          if (eat('('))
          {
            std::string_view which = takeWord();
            if (which == "sync")
              tableKind = llvm::UWTableKind::Sync;
            else if (which == "async")
              tableKind = llvm::UWTableKind::Async;
            else
              fail(p, "expected unwind table kind");
            need(')', "expected ')'");
          }
          builder.addUWTableAttr(tableKind);
          return;
        }
        case llvm::Attribute::Memory:
          p += word.size();
          builder.addMemoryAttr(readMemoryEffects());
          return;
        case llvm::Attribute::AllocSize:
        case llvm::Attribute::VScaleRange:
        case llvm::Attribute::AllocKind:
        case llvm::Attribute::NoFPClass:
        case llvm::Attribute::Range:
        case llvm::Attribute::Initializes:
          notRead(at, "the attribute " + std::string(word));
        default:
          builder.addAttribute(kind);
          p += word.size();
          return;
      }
    }

    // `(...)` of a memory attribute (parseMemoryAttr: a location's keyword before a ':' is a keyword there).
    llvm::MemoryEffects readMemoryEffects()
    {
      llvm::MemoryEffects effects = llvm::MemoryEffects::none();
      if (!eat('('))
        fail(p, "expected '('");
      bool seenLocation = false;
      do
      {
        std::optional<llvm::IRMemLocation> location;
        std::string_view word = memoryWord();
        if (word == "argmem")
          location = llvm::IRMemLocation::ArgMem;
        else if (word == "inaccessiblemem")
          location = llvm::IRMemLocation::InaccessibleMem;
        if (location)
        {
          p += word.size();
          if (!eat(':'))
            fail(p, "expected ':' after location");
          word = memoryWord();
        }
        std::optional<llvm::ModRefInfo> access;
        if (word == "none")
          access = llvm::ModRefInfo::NoModRef;
        else if (word == "read")
          access = llvm::ModRefInfo::Ref;
        else if (word == "write")
          access = llvm::ModRefInfo::Mod;
        else if (word == "readwrite")
          access = llvm::ModRefInfo::ModRef;
        if (!access)
          fail(p, location ? "expected access kind (none, read, write, readwrite)"
                           : "expected memory location (argmem, inaccessiblemem) or access kind (none, read, write, readwrite)");
        p += word.size();
        if (location)
        {
          seenLocation = true;
          effects = effects.getWithModRef(*location, *access);
        }
        else
        {
          if (seenLocation)
            fail(p, "default access kind must be specified first");
          effects = llvm::MemoryEffects(*access);
        }
        if (eat(')'))
          return effects;
      } while (eat(','));
      fail(p, "unterminated memory attribute");
    }

    // The keyword at p inside memory(...), where LLLexer ignores a ':' after an identifier.
    std::string_view memoryWord()
    {
      skip();
      const char* q = p;
      if (!isAlpha(*q) && *q != '_')
        return {};
      do
        q++;
      while (isWordChar(*q));
      return std::string_view(p, size_t(q - p));
    }

    // A function's attributes, or an attribute group's (parseFnAttributeValuePairs): the groups it names go to `groups`.
    void readFunctionAttributes(llvm::AttrBuilder& builder, std::vector<unsigned>* groups, bool inGroup)
    {
      builder.clear();
      llvm::MemoryEffects memory = llvm::MemoryEffects::unknown();
      for (;;)
      {
        char c = peek();
        if (c == '}')
          break;
        if (c == '"')
        {
          readStringAttribute(builder);
          continue;
        }
        if (c == '#' && isDigit(p[1]))
        {
          const char* at = p;
          unsigned group = readGroupID();
          if (inGroup)
            fail(at, "cannot have an attribute group reference in an attribute group");
          groups->push_back(group);
          continue;
        }
        const char* at = p;
        std::string_view word;
        llvm::Attribute::AttrKind kind = peekAttribute(word);
        if (word == "builtin")
          notRead(at, "the builtin attribute");
        if (word == "readnone" || word == "readonly" || word == "writeonly" || word == "argmemonly" ||
            word == "inaccessiblememonly" || word == "inaccessiblemem_or_argmemonly")
        {
          if (word == "readnone")
            memory &= llvm::MemoryEffects::none();
          else if (word == "readonly")
            memory &= llvm::MemoryEffects::readOnly();
          else if (word == "writeonly")
            memory &= llvm::MemoryEffects::writeOnly();
          else if (word == "argmemonly")
            memory &= llvm::MemoryEffects::argMemOnly();
          else if (word == "inaccessiblememonly")
            memory &= llvm::MemoryEffects::inaccessibleMemOnly();
          else
            memory &= llvm::MemoryEffects::inaccessibleOrArgMemOnly();
          p += word.size();
          continue;
        }
        if (kind == llvm::Attribute::None)
        {
          if (!inGroup)
            break;
          fail(at, "unterminated attribute group");
        }
        readEnumAttribute(kind, word, builder, inGroup);
        if (!llvm::Attribute::canUseAsFnAttr(kind) && kind != llvm::Attribute::Alignment)
          fail(at, "this attribute does not apply to functions");
      }
      if (memory != llvm::MemoryEffects::unknown())
        builder.addMemoryAttr(memory);
    }

    // `#N` at p (LLLexer's AttrGrpID).
    unsigned readGroupID()
    {
      const char* at = p++;
      uint64_t number = 0;
      do
      {
        number = number * 10 + unsigned(*p++ - '0');
        if (number > UINT32_MAX)
          fail(at, "invalid value number (too large)!");
      } while (isDigit(*p));
      return unsigned(number);
    }

    // A parameter's or a result's attributes (parseOptionalParamOrReturnAttrs).
    void readParameterAttributes(llvm::AttrBuilder& builder, bool isParameter)
    {
      builder.clear();
      for (;;)
      {
        if (peek() == '"')
        {
          readStringAttribute(builder);
          continue;
        }
        const char* at = p;
        std::string_view word;
        llvm::Attribute::AttrKind kind = peekAttribute(word);
        if (kind == llvm::Attribute::None)
          return;
        readEnumAttribute(kind, word, builder, false);
        if (isParameter && !llvm::Attribute::canUseAsParamAttr(kind))
          fail(at, "this attribute does not apply to parameters");
        if (!isParameter && !llvm::Attribute::canUseAsRetAttr(kind))
          fail(at, "this attribute does not apply to return values");
      }
    }

    // `attributes #N = { ... }` (parseUnnamedAttrGrp), at `attributes`.
    void readAttributeGroup()
    {
      const char* at = p;
      p += 10;
      skip();
      if (*p != '#' || !isDigit(p[1]))
        fail(p, "expected attribute group id");
      unsigned id = readGroupID();
      need('=', "expected '=' here");
      need('{', "expected '{' here");
      auto found = attributeGroups.find(id);
      if (found == attributeGroups.end())
        found = attributeGroups.emplace(id, llvm::AttrBuilder(context)).first;
      readFunctionAttributes(found->second, nullptr, true);
      need('}', "expected end of attribute group");
      if (!found->second.hasAttributes())
        fail(at, "attribute group has no attributes");
    }

    // Linkage and what follows it (parseOptionalLinkage, parseOptionalDSOLocal, parseOptionalVisibility,
    // parseOptionalDLLStorageClass).
    struct Linkage
    {
      unsigned linkage = llvm::GlobalValue::ExternalLinkage;
      bool hasLinkage = false;
      bool dsoLocal = false;
      unsigned visibility = llvm::GlobalValue::DefaultVisibility;
      unsigned dllStorage = llvm::GlobalValue::DefaultStorageClass;
    };

    Linkage readLinkage()
    {
      Linkage result;
      std::string_view word = peekWord();
      result.hasLinkage = true;
      if (word == "private")
        result.linkage = llvm::GlobalValue::PrivateLinkage;
      else if (word == "internal")
        result.linkage = llvm::GlobalValue::InternalLinkage;
      else if (word == "weak")
        result.linkage = llvm::GlobalValue::WeakAnyLinkage;
      else if (word == "weak_odr")
        result.linkage = llvm::GlobalValue::WeakODRLinkage;
      else if (word == "linkonce")
        result.linkage = llvm::GlobalValue::LinkOnceAnyLinkage;
      else if (word == "linkonce_odr")
        result.linkage = llvm::GlobalValue::LinkOnceODRLinkage;
      else if (word == "available_externally")
        result.linkage = llvm::GlobalValue::AvailableExternallyLinkage;
      else if (word == "appending")
        result.linkage = llvm::GlobalValue::AppendingLinkage;
      else if (word == "common")
        result.linkage = llvm::GlobalValue::CommonLinkage;
      else if (word == "extern_weak")
        result.linkage = llvm::GlobalValue::ExternalWeakLinkage;
      else if (word == "external")
        result.linkage = llvm::GlobalValue::ExternalLinkage;
      else
        result.hasLinkage = false;
      if (result.hasLinkage)
        p += word.size();
      if (eatWord("dso_local"))
        result.dsoLocal = true;
      else
        eatWord("dso_preemptable");
      word = peekWord();
      if (word == "default" || word == "hidden" || word == "protected")
      {
        result.visibility = word == "default"  ? llvm::GlobalValue::DefaultVisibility
                            : word == "hidden" ? llvm::GlobalValue::HiddenVisibility
                                               : llvm::GlobalValue::ProtectedVisibility;
        p += word.size();
      }
      word = peekWord();
      if (word == "dllimport" || word == "dllexport")
      {
        result.dllStorage =
          word == "dllimport" ? llvm::GlobalValue::DLLImportStorageClass : llvm::GlobalValue::DLLExportStorageClass;
        p += word.size();
      }
      if (result.dsoLocal && result.dllStorage == llvm::GlobalValue::DLLImportStorageClass)
        fail(p, "dso_location and DLL-StorageClass mismatch");
      return result;
    }

    // `thread_local`, `thread_local(model)` (parseOptionalThreadLocal).
    llvm::GlobalVariable::ThreadLocalMode readOptionalThreadLocal()
    {
      if (!eatWord("thread_local"))
        return llvm::GlobalVariable::NotThreadLocal;
      if (!eat('('))
        return llvm::GlobalVariable::GeneralDynamicTLSModel;
      llvm::GlobalVariable::ThreadLocalMode mode = llvm::GlobalVariable::NotThreadLocal;
      std::string_view word = takeWord();
      if (word == "localdynamic")
        mode = llvm::GlobalVariable::LocalDynamicTLSModel;
      else if (word == "initialexec")
        mode = llvm::GlobalVariable::InitialExecTLSModel;
      else if (word == "localexec")
        mode = llvm::GlobalVariable::LocalExecTLSModel;
      else
        fail(p, "expected localdynamic, initialexec or localexec");
      need(')', "expected ')' after thread local model");
      return mode;
    }

    // `unnamed_addr`, `local_unnamed_addr` (parseOptionalUnnamedAddr).
    llvm::GlobalValue::UnnamedAddr readOptionalUnnamedAddr()
    {
      if (eatWord("unnamed_addr"))
        return llvm::GlobalValue::UnnamedAddr::Global;
      if (eatWord("local_unnamed_addr"))
        return llvm::GlobalValue::UnnamedAddr::Local;
      return llvm::GlobalValue::UnnamedAddr::None;
    }

    // A calling convention (parseOptionalCallingConv), or C's.
    unsigned readOptionalCallingConvention()
    {
      std::string_view word = peekWord();
      if (word.empty())
        return llvm::CallingConv::C;
      if (word.size() > 2 && word[0] == 'c' && word[1] == 'c' && isDigit(word[2]))
      {
        // ("cc10": LLLexer's kw_cc, then the number.)
        p += 2;
        return readUInt32();
      }
      static const struct
      {
        const char* word;
        unsigned convention;
      } conventions[] = {
        {"ccc", llvm::CallingConv::C},
        {"fastcc", llvm::CallingConv::Fast},
        {"coldcc", llvm::CallingConv::Cold},
        {"cfguard_checkcc", llvm::CallingConv::CFGuard_Check},
        {"x86_stdcallcc", llvm::CallingConv::X86_StdCall},
        {"x86_fastcallcc", llvm::CallingConv::X86_FastCall},
        {"x86_regcallcc", llvm::CallingConv::X86_RegCall},
        {"x86_thiscallcc", llvm::CallingConv::X86_ThisCall},
        {"x86_vectorcallcc", llvm::CallingConv::X86_VectorCall},
        {"aarch64_vector_pcs", llvm::CallingConv::AArch64_VectorCall},
        {"aarch64_sve_vector_pcs", llvm::CallingConv::AArch64_SVE_VectorCall},
        {"x86_64_sysvcc", llvm::CallingConv::X86_64_SysV},
        {"win64cc", llvm::CallingConv::Win64},
        {"anyregcc", llvm::CallingConv::AnyReg},
        {"preserve_mostcc", llvm::CallingConv::PreserveMost},
        {"preserve_allcc", llvm::CallingConv::PreserveAll},
        {"preserve_nonecc", llvm::CallingConv::PreserveNone},
        {"ghccc", llvm::CallingConv::GHC},
        {"swiftcc", llvm::CallingConv::Swift},
        {"swifttailcc", llvm::CallingConv::SwiftTail},
        {"cxx_fast_tlscc", llvm::CallingConv::CXX_FAST_TLS},
        {"tailcc", llvm::CallingConv::Tail},
      };
      if (word == "cc")
      {
        p += 2;
        return readUInt32();
      }
      for (const auto& convention : conventions)
        if (word == convention.word)
        {
          p += word.size();
          return convention.convention;
        }
      return llvm::CallingConv::C;
    }

    // Globals (LLParser's parseNamedGlobal, parseGlobal, parseAliasOrIFunc, parseComdat, getGlobalVal).

    static bool isValidVisibilityForLinkage(unsigned visibility, unsigned linkage)
    {
      return !llvm::GlobalValue::isLocalLinkage(llvm::GlobalValue::LinkageTypes(linkage)) ||
             visibility == llvm::GlobalValue::DefaultVisibility;
    }

    static bool isValidDLLStorageClassForLinkage(unsigned storage, unsigned linkage)
    {
      return !llvm::GlobalValue::isLocalLinkage(llvm::GlobalValue::LinkageTypes(linkage)) ||
             storage == llvm::GlobalValue::DefaultStorageClass;
    }

    static std::string quoted(std::string_view sigil, std::string_view name)
    {
      return "'" + std::string(sigil) + std::string(name) + "'";
    }
    static llvm::StringRef ref(std::string_view text) { return llvm::StringRef(text.data(), text.size()); }

    // The global named `name`, of pointer type `type` (getGlobalVal): the one defined, or a forward reference's
    // placeholder, made here where there is none.
    llvm::GlobalValue* globalValue(const Name& name, llvm::Type* type, const char* at)
    {
      auto* pointerType = llvm::dyn_cast<llvm::PointerType>(type);
      if (!pointerType)
        fail(at, "global variable reference must have pointer type");
      if (name.number >= 0)
        notRead(at, "a numbered global");
      if (name.text.empty())
        notRead(at, "an unnamed global");
      bool made = false;
      GlobalEntry& entry = globals.insert(name.text, name.hash, made);
      if (!made)
      {
        if (entry.value->getType() != type)
          fail(at, quoted("@", name.text) + " defined with another type");
        return entry.value;
      }
      // (createGlobalFwdRef: the type it is made with does not matter, it is replaced.)
      entry.value = new llvm::GlobalVariable(module, llvm::Type::getInt8Ty(context), false,
                                             llvm::GlobalValue::ExternalWeakLinkage,
                                             nullptr, "", nullptr, llvm::GlobalVariable::NotThreadLocal,
                                             pointerType->getAddressSpace());
      entry.forwardAt = at;
      forwardGlobals++;
      return entry.value;
    }

    // The entry a definition of `name` fills: its forward reference's placeholder (taken out of the forward references),
    // or none. Fails on a second definition (LLParser: "redefinition of ...", where M->getNamedValue finds one).
    llvm::GlobalValue* takeForwardReference(const Name& name, const char* at, const char* what)
    {
      if (name.number >= 0)
        notRead(at, "a numbered global");
      if (name.text.empty())
        notRead(at, "an unnamed global");
      GlobalEntry* entry = globals.find(name.text, name.hash);
      if (!entry)
        return nullptr;
      if (!entry->forwardAt)
        fail(at, std::string("redefinition of ") + what + " " + quoted("@", name.text));
      return entry->value;
    }

    // Records `value` as the definition of `name`.
    void defineGlobal(const Name& name, llvm::GlobalValue* value)
    {
      bool made = false;
      GlobalEntry& entry = globals.insert(name.text, name.hash, made);
      if (!made && entry.forwardAt)
        forwardGlobals--;
      entry.value = value;
      entry.forwardAt = nullptr;
    }

    // The comdat named `name` (getComdat): defined, or made here and recorded as a forward reference.
    llvm::Comdat* comdat(std::string_view name, const char* at)
    {
      bool made = false;
      ComdatEntry& entry = comdats.insert(name, hashOf(name), made);
      if (made)
      {
        entry.comdat = module.getOrInsertComdat(ref(name));
        entry.forwardAt = at;
        forwardComdats++;
      }
      return entry.comdat;
    }

    // `comdat`, `comdat($name)` (parseOptionalComdat): null where there is none.
    llvm::Comdat* readOptionalComdat(std::string_view globalName)
    {
      skip();
      const char* at = p;
      if (!eatWord("comdat"))
        return nullptr;
      if (eat('('))
      {
        skip();
        if (*p != '$')
          fail(p, "expected comdat variable");
        const char* nameAt = p;
        Name name = readName();
        if (name.number >= 0 || *p == ':')
          fail(nameAt, "expected comdat variable");
        llvm::Comdat* result = comdat(name.text, nameAt);
        need(')', "expected ')' after comdat var");
        return result;
      }
      if (globalName.empty())
        fail(p, "comdat cannot be unnamed");
      return comdat(globalName, at);
    }

    // `$name = comdat kind` (parseComdat), at `$`.
    void readComdat()
    {
      const char* at = p;
      Name name = readName();
      if (name.number >= 0 || *p == ':')
        fail(at, "expected top-level entity");
      need('=', "expected '=' here");
      if (!eatWord("comdat"))
        fail(p, "expected comdat type");
      std::string_view kind = takeWord();
      llvm::Comdat::SelectionKind selection = llvm::Comdat::Any;
      if (kind == "any")
        selection = llvm::Comdat::Any;
      else if (kind == "exactmatch")
        selection = llvm::Comdat::ExactMatch;
      else if (kind == "largest")
        selection = llvm::Comdat::Largest;
      else if (kind == "nodeduplicate")
        selection = llvm::Comdat::NoDeduplicate;
      else if (kind == "samesize")
        selection = llvm::Comdat::SameSize;
      else
        fail(p, "unknown selection kind");
      bool made = false;
      ComdatEntry& entry = comdats.insert(name.text, hashOf(name.text), made);
      if (!made && !entry.forwardAt)
        fail(at, "redefinition of comdat " + quoted("$", name.text));
      if (made)
        entry.comdat = module.getOrInsertComdat(ref(name.text));
      else
        forwardComdats--;
      entry.forwardAt = nullptr;
      entry.comdat->setSelectionKind(selection);
    }

    // `@name = ...` (parseNamedGlobal), at `@`.
    void readNamedGlobal()
    {
      const char* nameAt = p;
      Name name = readName();
      need('=', "expected '=' in global variable");
      Linkage linkage = readLinkage();
      llvm::GlobalVariable::ThreadLocalMode threadLocal = readOptionalThreadLocal();
      llvm::GlobalValue::UnnamedAddr unnamedAddr = readOptionalUnnamedAddr();
      std::string_view word = peekWord();
      if (word == "alias")
      {
        p += word.size();
        readAlias(name, nameAt, linkage, threadLocal, unnamedAddr);
      }
      else if (word == "ifunc")
        notRead(p, "an ifunc");
      else
        readGlobalVariable(name, nameAt, linkage, threadLocal, unnamedAddr);
    }

    // A global variable's definition after its linkage (parseGlobal).
    void readGlobalVariable(const Name& name, const char* nameAt, const Linkage& linkage,
                            llvm::GlobalVariable::ThreadLocalMode threadLocal, llvm::GlobalValue::UnnamedAddr unnamedAddr)
    {
      if (!isValidVisibilityForLinkage(linkage.visibility, linkage.linkage))
        fail(nameAt, "symbol with local linkage must have default visibility");
      if (!isValidDLLStorageClassForLinkage(linkage.dllStorage, linkage.linkage))
        fail(nameAt, "symbol with local linkage cannot have a DLL storage class");
      unsigned addressSpace = readOptionalAddressSpace(0);
      bool externallyInitialized = eatWord("externally_initialized");
      bool isConstant = false;
      if (eatWord("constant"))
        isConstant = true;
      else if (!eatWord("global"))
        fail(p, "expected 'global' or 'constant'");
      skip();
      const char* typeAt = p;
      llvm::Type* type = readType();
      llvm::Constant* initializer = nullptr;
      if (!linkage.hasLinkage || !llvm::GlobalValue::isValidDeclarationLinkage(llvm::GlobalValue::LinkageTypes(linkage.linkage)))
        initializer = readConstant(type);
      if (type->isFunctionTy() || !llvm::PointerType::isValidElementType(type))
        fail(typeAt, "invalid type for global variable");
      llvm::GlobalValue* forward = takeForwardReference(name, nameAt, "global");
      auto* global = new llvm::GlobalVariable(module, type, false, llvm::GlobalValue::ExternalLinkage, nullptr, ref(name.text),
                                              nullptr, llvm::GlobalVariable::NotThreadLocal, addressSpace);
      if (initializer)
        global->setInitializer(initializer);
      global->setConstant(isConstant);
      global->setLinkage(llvm::GlobalValue::LinkageTypes(linkage.linkage));
      if (linkage.dsoLocal)
        global->setDSOLocal(true);
      global->setVisibility(llvm::GlobalValue::VisibilityTypes(linkage.visibility));
      global->setDLLStorageClass(llvm::GlobalValue::DLLStorageClassTypes(linkage.dllStorage));
      global->setExternallyInitialized(externallyInitialized);
      global->setThreadLocalMode(threadLocal);
      global->setUnnamedAddr(unnamedAddr);
      if (forward)
      {
        if (forward->getAddressSpace() != addressSpace)
          fail(typeAt, "forward reference and definition of global have different types");
        forward->replaceAllUsesWith(global);
        forward->eraseFromParent();
      }
      defineGlobal(name, global);
      while (eat(','))
      {
        skip();
        std::string_view word = peekWord();
        if (word == "section")
        {
          p += word.size();
          global->setSection(ref(readString("expected global section string")));
        }
        else if (word == "partition")
        {
          p += word.size();
          global->setPartition(ref(readString("expected partition string")));
        }
        else if (word == "align")
          global->setAlignment(readAlignment(false));
        else if (word == "comdat")
          global->setComdat(readOptionalComdat(name.text));
        else if (*p == '!' && isMetadataNameStart(p[1]))
          readGlobalObjectAttachment(*global);
        else if (word == "code_model" || word == "no_sanitize_address" || word == "no_sanitize_hwaddress" ||
                 word == "sanitize_memtag" || word == "sanitize_address_dyninit")
          notRead(p, std::string("a global's ") + std::string(word));
        else
          fail(p, "unknown global variable property!");
      }
      llvm::AttrBuilder attributes(context);
      std::vector<unsigned> groups;
      readFunctionAttributes(attributes, &groups, false);
      if (attributes.hasAttributes() || !groups.empty())
      {
        global->setAttributes(llvm::AttributeSet::get(context, attributes));
        if (!groups.empty())
          groupReferences.push_back({global, std::move(groups)});
      }
    }

    // An alias's definition after `alias` (parseAliasOrIFunc).
    void readAlias(const Name& name, const char* nameAt, const Linkage& linkage,
                   llvm::GlobalVariable::ThreadLocalMode threadLocal,
                   llvm::GlobalValue::UnnamedAddr unnamedAddr)
    {
      auto linkageType = llvm::GlobalValue::LinkageTypes(linkage.linkage);
      if (!llvm::GlobalAlias::isValidLinkage(linkageType))
        fail(nameAt, "invalid linkage type for alias");
      if (!isValidVisibilityForLinkage(linkage.visibility, linkage.linkage))
        fail(nameAt, "symbol with local linkage must have default visibility");
      if (!isValidDLLStorageClassForLinkage(linkage.dllStorage, linkage.linkage))
        fail(nameAt, "symbol with local linkage cannot have a DLL storage class");
      skip();
      const char* typeAt = p;
      llvm::Type* type = readType();
      need(',', "expected comma after alias or ifunc's type");
      skip();
      const char* aliaseeAt = p;
      std::string_view word = peekWord();
      llvm::Constant* aliasee = nullptr;
      if (word == "bitcast" || word == "getelementptr" || word == "addrspacecast" || word == "inttoptr")
      {
        p += word.size();
        aliasee = readConstantExpression(word, aliaseeAt);
      }
      else
        aliasee = readTypeAndConstant();
      auto* pointerType = llvm::dyn_cast<llvm::PointerType>(aliasee->getType());
      if (!pointerType)
        fail(aliaseeAt, "An alias or ifunc must have pointer type");
      llvm::GlobalValue* forward = takeForwardReference(name, nameAt, "global");
      std::unique_ptr<llvm::GlobalAlias> alias(
        llvm::GlobalAlias::create(type, pointerType->getAddressSpace(), linkageType, ref(name.text), aliasee, nullptr));
      alias->setThreadLocalMode(threadLocal);
      alias->setVisibility(llvm::GlobalValue::VisibilityTypes(linkage.visibility));
      alias->setDLLStorageClass(llvm::GlobalValue::DLLStorageClassTypes(linkage.dllStorage));
      alias->setUnnamedAddr(unnamedAddr);
      if (linkage.dsoLocal)
        alias->setDSOLocal(true);
      while (eat(','))
      {
        if (!eatWord("partition"))
          fail(p, "unknown alias or ifunc property!");
        alias->setPartition(ref(readString("expected partition string")));
      }
      if (forward)
      {
        if (forward->getType() != alias->getType())
          fail(typeAt, "forward reference and definition of alias have different types");
        forward->replaceAllUsesWith(alias.get());
        forward->eraseFromParent();
      }
      llvm::GlobalAlias* inserted = alias.release();
      module.insertAlias(inserted);
      defineGlobal(name, inserted);
    }

    // Functions (LLParser's parseDeclare, parseDefine, parseFunctionHeader).

    // `declare ...`, at `declare`.
    void readDeclare()
    {
      p += 7;
      std::vector<std::pair<unsigned, llvm::MDNode*>> attachments;
      while (peek() == '!' && isMetadataNameStart(p[1]))
      {
        unsigned kind = 0;
        llvm::MDNode* node = readAttachment(kind);
        attachments.push_back({kind, node});
      }
      llvm::SmallVector<Argument, 8> arguments;
      llvm::Function* declared = readFunctionHeader(false, arguments);
      for (auto& [kind, node] : attachments)
        declared->addMetadata(kind, *node);
    }

    // `define ...`, at `define`.
    void readDefine()
    {
      p += 6;
      llvm::SmallVector<Argument, 8> arguments;
      llvm::Function* defined = readFunctionHeader(true, arguments);
      while (peek() == '!' && isMetadataNameStart(p[1]))
        readGlobalObjectAttachment(*defined);
      readFunctionBody(*defined, arguments);
    }

    // An argument of a function's header (parseArgumentList's ArgInfo).
    struct Argument
    {
      const char* at;
      llvm::Type* type;
      llvm::AttributeSet attributes;
      Name name;
    };

    // A function's header (parseFunctionHeader): the function, made, and its arguments as the header has them.
    llvm::Function* readFunctionHeader(bool isDefine, llvm::SmallVectorImpl<Argument>& arguments)
    {
      skip();
      const char* linkageAt = p;
      Linkage linkage = readLinkage();
      unsigned callingConvention = readOptionalCallingConvention();
      llvm::AttrBuilder resultAttributes(context);
      readParameterAttributes(resultAttributes, false);
      skip();
      const char* resultAt = p;
      llvm::Type* result = readType(true);
      switch (llvm::GlobalValue::LinkageTypes(linkage.linkage))
      {
        case llvm::GlobalValue::ExternalLinkage:
          break;
        case llvm::GlobalValue::ExternalWeakLinkage:
          if (isDefine)
            fail(linkageAt, "invalid linkage for function definition");
          break;
        case llvm::GlobalValue::PrivateLinkage:
        case llvm::GlobalValue::InternalLinkage:
        case llvm::GlobalValue::AvailableExternallyLinkage:
        case llvm::GlobalValue::LinkOnceAnyLinkage:
        case llvm::GlobalValue::LinkOnceODRLinkage:
        case llvm::GlobalValue::WeakAnyLinkage:
        case llvm::GlobalValue::WeakODRLinkage:
          if (!isDefine)
            fail(linkageAt, "invalid linkage for function declaration");
          break;
        case llvm::GlobalValue::AppendingLinkage:
        case llvm::GlobalValue::CommonLinkage:
          fail(linkageAt, "invalid function linkage type");
      }
      if (!isValidVisibilityForLinkage(linkage.visibility, linkage.linkage))
        fail(linkageAt, "symbol with local linkage must have default visibility");
      if (!isValidDLLStorageClassForLinkage(linkage.dllStorage, linkage.linkage))
        fail(linkageAt, "symbol with local linkage cannot have a DLL storage class");
      if (!llvm::FunctionType::isValidReturnType(result))
        fail(resultAt, "invalid function return type");
      skip();
      const char* nameAt = p;
      if (*p != '@')
        fail(p, "expected function name");
      Name name = readName();
      if (name.number >= 0)
        notRead(nameAt, "a numbered function");
      if (name.text.empty())
        notRead(nameAt, "an unnamed function");
      if (peek() != '(')
        fail(p, "expected '(' in function argument list");
      p++;
      bool isVarArg = false;
      uint64_t nextArgumentID = 0;
      if (!eat(')'))
      {
        do
        {
          skip();
          if (p[0] == '.' && p[1] == '.' && p[2] == '.')
          {
            p += 3;
            isVarArg = true;
            break;
          }
          Argument argument;
          argument.at = p;
          argument.type = readType();
          llvm::AttrBuilder attributes(context);
          readParameterAttributes(attributes, true);
          if (argument.type->isVoidTy())
            fail(argument.at, "argument can not have void type");
          if (peek() == '%')
          {
            const char* argumentNameAt = p;
            argument.name = readName();
            if (argument.name.number < 0 && argument.name.text.empty())
              notRead(argumentNameAt, "an argument named \"\"");
            if (argument.name.number >= 0 && uint64_t(argument.name.number) < nextArgumentID)
              fail(argument.at, "argument expected to be numbered '%" + std::to_string(nextArgumentID) + "' or greater");
          }
          // (An argument without a name has a number, the next one where the text gives none.)
          if (argument.name.text.empty())
          {
            if (argument.name.number < 0)
              argument.name.number = int64_t(nextArgumentID);
            nextArgumentID = uint64_t(argument.name.number) + 1;
          }
          if (!argument.type->isFirstClassType())
            fail(argument.at, "invalid type for function argument");
          argument.attributes = llvm::AttributeSet::get(context, attributes);
          arguments.push_back(argument);
        } while (eat(','));
        need(')', "expected ')' at end of argument list");
      }
      llvm::GlobalValue::UnnamedAddr unnamedAddr = readOptionalUnnamedAddr();
      unsigned addressSpace = readOptionalAddressSpace(module.getDataLayout().getProgramAddressSpace());
      llvm::AttrBuilder functionAttributes(context);
      std::vector<unsigned> groups;
      readFunctionAttributes(functionAttributes, &groups, false);
      std::string_view section;
      std::string_view partition;
      std::string_view gc;
      llvm::MaybeAlign alignment;
      llvm::Constant* prefix = nullptr;
      llvm::Constant* prologue = nullptr;
      llvm::Constant* personality = nullptr;
      if (eatWord("section"))
        section = readString();
      if (eatWord("partition"))
        partition = readString();
      llvm::Comdat* functionComdat = readOptionalComdat(name.text);
      if (peekWord() == "align")
        alignment = readAlignment(false);
      if (eatWord("gc"))
        gc = readString();
      if (eatWord("prefix"))
        prefix = readTypeAndConstant();
      if (eatWord("prologue"))
        prologue = readTypeAndConstant();
      if (eatWord("personality"))
        personality = readTypeAndConstant();
      if (llvm::MaybeAlign attributeAlignment = functionAttributes.getAlignment())
      {
        alignment = attributeAlignment;
        functionAttributes.removeAttribute(llvm::Attribute::Alignment);
      }
      std::vector<llvm::Type*> parameterTypes;
      llvm::SmallVector<llvm::AttributeSet, 8> parameterAttributes;
      for (const Argument& argument : arguments)
      {
        parameterTypes.push_back(argument.type);
        parameterAttributes.push_back(argument.attributes);
      }
      llvm::AttributeList attributeList =
        llvm::AttributeList::get(context, llvm::AttributeSet::get(context, functionAttributes),
                                 llvm::AttributeSet::get(context, resultAttributes), parameterAttributes);
      if (attributeList.hasParamAttr(0, llvm::Attribute::StructRet) && !result->isVoidTy())
        fail(resultAt, "functions with 'sret' argument must return void");
      llvm::FunctionType* functionType = llvm::FunctionType::get(result, parameterTypes, isVarArg);
      llvm::PointerType* pointerType = llvm::PointerType::get(functionType, addressSpace);
      llvm::GlobalValue* forward = nullptr;
      if (GlobalEntry* entry = globals.find(name.text, name.hash))
      {
        if (!entry->forwardAt)
          fail(nameAt, llvm::isa<llvm::Function>(entry->value) ? "invalid redefinition of function " + quoted("", name.text)
                                                                : "redefinition of function " + quoted("@", name.text));
        forward = entry->value;
        if (forward->getType() != pointerType)
          fail(entry->forwardAt, "invalid forward reference to function " + quoted("", name.text) + " with wrong type");
      }
      llvm::Function* function = llvm::Function::Create(functionType, llvm::GlobalValue::ExternalLinkage, addressSpace,
                                                        ref(name.text), &module);
      defineGlobal(name, function);
      function->setLinkage(llvm::GlobalValue::LinkageTypes(linkage.linkage));
      if (linkage.dsoLocal)
        function->setDSOLocal(true);
      function->setVisibility(llvm::GlobalValue::VisibilityTypes(linkage.visibility));
      function->setDLLStorageClass(llvm::GlobalValue::DLLStorageClassTypes(linkage.dllStorage));
      function->setCallingConv(callingConvention);
      function->setAttributes(attributeList);
      function->setUnnamedAddr(unnamedAddr);
      if (alignment)
        function->setAlignment(*alignment);
      function->setSection(ref(section));
      function->setPartition(ref(partition));
      function->setComdat(functionComdat);
      function->setPersonalityFn(personality);
      if (!gc.empty())
        function->setGC(std::string(gc));
      function->setPrefixData(prefix);
      function->setPrologueData(prologue);
      if (!groups.empty())
        groupReferences.push_back({function, std::move(groups)});
      llvm::Function::arg_iterator argumentValue = function->arg_begin();
      for (const Argument& argument : arguments)
      {
        if (!argument.name.text.empty())
        {
          argumentValue->setName(ref(argument.name.text));
          if (argumentValue->getName() != ref(argument.name.text))
            fail(argument.at, "redefinition of argument " + quoted("%", argument.name.text));
        }
        ++argumentValue;
      }
      if (forward)
      {
        forward->replaceAllUsesWith(function);
        forward->eraseFromParent();
      }
      return function;
    }

    // The module's start (parseTargetDefinitions): `target datalayout`, `target triple`, `source_filename`; then the data
    // layout, parsed.
    void readTargetDefinitions()
    {
      std::string_view layout;
      const char* layoutAt = nullptr;
      for (;;)
      {
        std::string_view word = peekWord();
        if (word == "target")
        {
          p += word.size();
          std::string_view property = takeWord();
          if (property == "triple")
          {
            need('=', "expected '=' after target triple");
            module.setTargetTriple(ref(readString()));
          }
          else if (property == "datalayout")
          {
            need('=', "expected '=' after target datalayout");
            skip();
            layoutAt = p;
            layout = readString();
          }
          else
            fail(p, "unknown target property");
        }
        else if (word == "source_filename")
        {
          p += word.size();
          need('=', "expected '=' after source_filename");
          module.setSourceFileName(ref(readString()));
        }
        else
          break;
      }
      std::string layoutText = layoutAt ? std::string(layout) : module.getDataLayoutStr();
      llvm::Expected<llvm::DataLayout> dataLayout = llvm::DataLayout::parse(layoutText);
      if (!dataLayout)
        fail(layoutAt ? layoutAt : p, llvm::toString(dataLayout.takeError()));
      module.setDataLayout(*dataLayout);
    }

    // Values (LLParser's parseValID and convertValIDToValue, read as one: the type is known before the value wherever kpp
    // writes one, and nothing is made between the two but for a call's callee, which waits for its arguments: Callee).

    // `constant` where it has type `type`.
    llvm::Constant* checked(llvm::Constant* constant, llvm::Type* type, const char* at)
    {
      if (constant->getType() != type)
        fail(at, "constant expression type mismatch");
      return constant;
    }

    // The value of type `type` at p (parseValue): a function's local values only where `local` says so (in its body).
    llvm::Value* readValue(llvm::Type* type, bool local)
    {
      skip();
      const char* at = p;
      if (type->isFunctionTy())
        fail(at, "functions are not values, refer to them as pointers");
      switch (*p)
      {
        case '%':
        {
          if (!local)
            fail(at, "invalid use of function-local name");
          Name name = readName();
          return localValue(name, type, at);
        }
        case '@':
        {
          Name name = readName();
          return globalValue(name, type, at);
        }
        case '{':
        {
          p++;
          llvm::SmallVector<llvm::Constant*, 16> elements;
          readConstantList(elements);
          need('}', "expected end of struct constant");
          return structConstant(type, elements, false, at);
        }
        case '<':
        {
          p++;
          bool packed = eat('{');
          skip();
          const char* firstAt = p;
          llvm::SmallVector<llvm::Constant*, 16> elements;
          readConstantList(elements);
          if (packed)
            need('}', "expected end of packed struct");
          need('>', "expected end of constant");
          if (packed)
            return structConstant(type, elements, true, at);
          if (elements.empty())
            fail(at, "constant vector must not be empty");
          llvm::Type* elementType = elements[0]->getType();
          if (!elementType->isIntegerTy() && !elementType->isFloatingPointTy() && !elementType->isPointerTy())
            fail(firstAt, "vector elements must have integer, pointer or floating point type");
          for (llvm::Constant* element : elements)
            if (element->getType() != elementType)
              fail(firstAt, "a vector element is not of the first one's type");
          return checked(llvm::ConstantVector::get(elements), type, at);
        }
        case '[':
        {
          p++;
          skip();
          const char* firstAt = p;
          llvm::SmallVector<llvm::Constant*, 16> elements;
          readConstantList(elements);
          need(']', "expected end of array constant");
          if (elements.empty())
          {
            if (!type->isArrayTy() || llvm::cast<llvm::ArrayType>(type)->getNumElements() != 0)
              fail(at, "invalid empty array initializer");
            return llvm::UndefValue::get(type);
          }
          llvm::Type* elementType = elements[0]->getType();
          if (!elementType->isFirstClassType())
            fail(firstAt, "invalid array element type");
          llvm::ArrayType* arrayType = llvm::ArrayType::get(elementType, elements.size());
          for (llvm::Constant* element : elements)
            if (element->getType() != elementType)
              fail(firstAt, "an array element is not of the first one's type");
          return checked(llvm::ConstantArray::get(arrayType, elements), type, at);
        }
        default:
          break;
      }
      if (atNumber())
      {
        bool isFloat = false;
        scanNumber(isFloat);
        if (isFloat)
          return floatConstant(readFloat(), type, at);
        Integer integer = readInteger();
        if (!type->isIntegerTy())
          fail(at, "integer constant must have integer type");
        return integerConstant(integer, llvm::cast<llvm::IntegerType>(type));
      }
      std::string_view word = takeWord();
      if (word.empty())
        fail(at, "expected value token");
      if (word == "null")
      {
        if (!type->isPointerTy())
          fail(at, "null must be a pointer type");
        return llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(type));
      }
      if (word == "true" || word == "false")
        return checked(word == "true" ? llvm::ConstantInt::getTrue(context) : llvm::ConstantInt::getFalse(context), type, at);
      if (word == "undef" || word == "poison" || word == "zeroinitializer")
      {
        if (!type->isFirstClassType() || type->isLabelTy())
          fail(at, "invalid type for " + std::string(word == "zeroinitializer" ? "null" : word) + " constant");
        if (word == "undef")
          return llvm::UndefValue::get(type);
        if (word == "poison")
          return llvm::PoisonValue::get(type);
        if (auto* extension = llvm::dyn_cast<llvm::TargetExtType>(type))
          if (!extension->hasProperty(llvm::TargetExtType::HasZeroInit))
            fail(at, "invalid type for null constant");
        return llvm::Constant::getNullValue(type);
      }
      if (word == "none")
      {
        if (!type->isTokenTy())
          fail(at, "invalid type for none constant");
        return llvm::Constant::getNullValue(type);
      }
      if (word == "c")
      {
        std::string_view text = readString("expected string");
        return checked(llvm::ConstantDataArray::getString(context, ref(text), false), type, at);
      }
      if (word == "asm")
        fail(at, "invalid type for inline asm constraint string");
      if ((word[0] == 'u' || word[0] == 's') && word.size() > 3 && word[1] == '0' && word[2] == 'x' && isHexDigit(word[3]))
        return hexIntegerConstant(word, type, at);
      return checked(readConstantExpression(word, at), type, at);
    }

    // The constants of a list, up to (not past) a '}', ']', '>' or ')' (parseGlobalValueVector).
    void readConstantList(llvm::SmallVectorImpl<llvm::Constant*>& elements)
    {
      char c = peek();
      if (c == '}' || c == ']' || c == '>' || c == ')')
        return;
      do
      {
        if (peekWord() == "inrange")
          return;
        elements.push_back(readTypeAndConstant());
      } while (eat(','));
    }

    // A struct's constant (convertValIDToValue's t_ConstantStruct).
    llvm::Constant* structConstant(llvm::Type* type, llvm::ArrayRef<llvm::Constant*> elements, bool packed, const char* at)
    {
      auto* structType = llvm::dyn_cast<llvm::StructType>(type);
      if (!structType)
        fail(at, "constant expression type mismatch");
      if (structType->getNumElements() != elements.size())
        fail(at, "initializer with struct type has wrong # elements");
      if (structType->isPacked() != packed)
        fail(at, "packed'ness of initializer and type don't match");
      for (unsigned i = 0; i < elements.size(); i++)
        if (elements[i]->getType() != structType->getElementType(i))
          fail(at, "element " + std::to_string(i) + " of struct initializer doesn't match struct element type");
      return llvm::ConstantStruct::get(structType, elements);
    }

    // A floating point constant of type `type` (convertValIDToValue's t_APFloat).
    llvm::Constant* floatConstant(llvm::APFloat value, llvm::Type* type, const char* at)
    {
      if (!type->isFloatingPointTy() || !llvm::ConstantFP::isValueValidForType(type, value))
        fail(at, "floating point constant invalid for type");
      if (&value.getSemantics() == &llvm::APFloat::IEEEdouble())
      {
        bool isSignaling = value.isSignaling();
        bool ignored = false;
        if (type->isHalfTy())
          value.convert(llvm::APFloat::IEEEhalf(), llvm::APFloat::rmNearestTiesToEven, &ignored);
        else if (type->isBFloatTy())
          value.convert(llvm::APFloat::BFloat(), llvm::APFloat::rmNearestTiesToEven, &ignored);
        else if (type->isFloatTy())
          value.convert(llvm::APFloat::IEEEsingle(), llvm::APFloat::rmNearestTiesToEven, &ignored);
        if (isSignaling)
        {
          llvm::APInt payload = value.bitcastToAPInt();
          value = llvm::APFloat::getSNaN(value.getSemantics(), value.isNegative(), &payload);
        }
      }
      llvm::Constant* constant = llvm::ConstantFP::get(context, value);
      if (constant->getType() != type)
        fail(at, "floating point constant does not have the type it is given");
      return constant;
    }

    // A constant expression after its keyword `word` (parseValID's), of the type it makes.
    llvm::Constant* readConstantExpression(std::string_view word, const char* at)
    {
      static const struct
      {
        const char* word;
        llvm::Instruction::CastOps operation;
      } casts[] = {
        {"trunc", llvm::Instruction::Trunc},
        {"bitcast", llvm::Instruction::BitCast},
        {"addrspacecast", llvm::Instruction::AddrSpaceCast},
        {"inttoptr", llvm::Instruction::IntToPtr},
        {"ptrtoint", llvm::Instruction::PtrToInt},
      };
      for (const auto& cast : casts)
        if (word == cast.word)
        {
          need('(', "expected '(' after constantexpr cast");
          llvm::Constant* source = readTypeAndConstant();
          needWord("to", "expected 'to' in constantexpr cast");
          llvm::Type* destination = readType();
          need(')', "expected ')' at end of constantexpr cast");
          if (!llvm::CastInst::castIsValid(cast.operation, source, destination))
            fail(at, "invalid cast opcode for cast from a type to another");
          return llvm::ConstantExpr::getCast(cast.operation, source, destination);
        }
      static const struct
      {
        const char* word;
        unsigned operation;
      } binaries[] = {
        {"add", llvm::Instruction::Add},
        {"sub", llvm::Instruction::Sub},
        {"mul", llvm::Instruction::Mul},
        {"xor", llvm::Instruction::Xor},
      };
      for (const auto& binary : binaries)
        if (word == binary.word)
        {
          bool noUnsignedWrap = false;
          bool noSignedWrap = false;
          if (binary.operation != llvm::Instruction::Xor)
          {
            if (eatWord("nuw"))
              noUnsignedWrap = true;
            if (eatWord("nsw"))
            {
              noSignedWrap = true;
              if (eatWord("nuw"))
                noUnsignedWrap = true;
            }
          }
          need('(', "expected '(' in binary constantexpr");
          llvm::Constant* left = readTypeAndConstant();
          need(',', "expected comma in binary constantexpr");
          llvm::Constant* right = readTypeAndConstant();
          need(')', "expected ')' in binary constantexpr");
          if (left->getType() != right->getType())
            fail(at, "operands of constexpr must have same type");
          if (!left->getType()->isIntOrIntVectorTy())
            fail(at, "constexpr requires integer or integer vector operands");
          unsigned flags = (noUnsignedWrap ? unsigned(llvm::OverflowingBinaryOperator::NoUnsignedWrap) : 0) |
                           (noSignedWrap ? unsigned(llvm::OverflowingBinaryOperator::NoSignedWrap) : 0);
          return llvm::ConstantExpr::get(binary.operation, left, right, flags);
        }
      if (word == "getelementptr")
      {
        llvm::GEPNoWrapFlags flags = llvm::GEPNoWrapFlags::none();
        for (;;)
          if (eatWord("inbounds"))
            flags |= llvm::GEPNoWrapFlags::inBounds();
          else if (eatWord("nusw"))
            flags |= llvm::GEPNoWrapFlags::noUnsignedSignedWrap();
          else if (eatWord("nuw"))
            flags |= llvm::GEPNoWrapFlags::noUnsignedWrap();
          else
            break;
        if (peekWord() == "inrange")
          notRead(p, "a getelementptr's inrange");
        need('(', "expected '(' in constantexpr");
        llvm::Type* sourceType = readType();
        need(',', "expected comma after getelementptr's type");
        llvm::SmallVector<llvm::Constant*, 16> elements;
        readConstantList(elements);
        need(')', "expected ')' in constantexpr");
        if (elements.empty() || !elements[0]->getType()->isPtrOrPtrVectorTy())
          fail(at, "base of getelementptr must be a pointer");
        llvm::Type* baseType = elements[0]->getType();
        unsigned width = baseType->isVectorTy() ? llvm::cast<llvm::FixedVectorType>(baseType)->getNumElements() : 0;
        llvm::ArrayRef<llvm::Constant*> indices(elements.begin() + 1, elements.end());
        for (llvm::Constant* index : indices)
        {
          llvm::Type* indexType = index->getType();
          if (!indexType->isIntOrIntVectorTy())
            fail(at, "getelementptr index must be an integer");
          if (auto* vectorType = llvm::dyn_cast<llvm::VectorType>(indexType))
          {
            unsigned count = llvm::cast<llvm::FixedVectorType>(vectorType)->getNumElements();
            if (width && count != width)
              fail(at, "getelementptr vector index has a wrong number of elements");
            width = count;
          }
        }
        llvm::SmallPtrSet<llvm::Type*, 4> visited;
        if (!indices.empty() && !sourceType->isSized(&visited))
          fail(at, "base element of getelementptr must be sized");
        if (!llvm::GetElementPtrInst::getIndexedType(sourceType, indices))
          fail(at, "invalid getelementptr indices");
        return llvm::ConstantExpr::getGetElementPtr(sourceType, elements[0], indices, flags, std::nullopt);
      }
      static const char* const unsupported[] = {
        "extractvalue", "insertvalue", "udiv", "sdiv", "urem", "srem", "fadd", "fsub", "fmul", "fdiv", "frem", "and", "or",
        "lshr", "ashr", "shl", "fneg", "select", "zext", "sext", "fptrunc", "fpext", "uitofp", "sitofp", "fptoui", "fptosi",
        "icmp", "fcmp",
      };
      for (const char* expression : unsupported)
        if (word == expression)
          fail(at, std::string(word) + " constexprs are no longer supported");
      if (word == "splat" || word == "shufflevector" || word == "insertelement" || word == "extractelement" ||
          word == "blockaddress" || word == "dso_local_equivalent" || word == "no_cfi" || word == "ptrauth")
        notRead(at, "the constant " + std::string(word));
      fail(at, "expected value token");
    }

    // `u0x...` or `s0x...` (LLLexer's hexadecimal APSInt: as wide as its value's highest bit that is set, unsigned or
    // signed), of type `type`: extended (zero or sign) or truncated to its width.
    llvm::Constant* hexIntegerConstant(std::string_view word, llvm::Type* type, const char* at)
    {
      std::string_view digits = word.substr(3);
      if (!std::all_of(digits.begin(), digits.end(), isHexDigit))
        fail(at, "expected value token");
      llvm::APInt bits(unsigned(digits.size() * 4), llvm::StringRef(digits.data(), digits.size()), 16);
      unsigned activeBits = bits.getActiveBits();
      if (activeBits > 0 && activeBits < bits.getBitWidth())
        bits = bits.trunc(activeBits);
      llvm::APSInt value(bits, word[0] == 'u');
      if (!type->isIntegerTy())
        fail(at, "integer constant must have integer type");
      return llvm::ConstantInt::get(context, value.extOrTrunc(type->getPrimitiveSizeInBits()));
    }

    // A constant of type `type` (parseGlobalValue).
    llvm::Constant* readConstant(llvm::Type* type) { return llvm::cast<llvm::Constant>(readValue(type, false)); }

    // A type and a constant of it (parseGlobalTypeAndValue).
    llvm::Constant* readTypeAndConstant() { return readConstant(readType()); }

    // A type and a value of it in a function's body (parseTypeAndValue).
    llvm::Value* readTypeAndValue(const char** at = nullptr)
    {
      skip();
      if (at)
        *at = p;
      llvm::Type* type = readType();
      return readValue(type, true);
    }

    // `label %name` (parseTypeAndBasicBlock).
    llvm::BasicBlock* readTypeAndBlock()
    {
      const char* at = nullptr;
      auto* block = llvm::dyn_cast<llvm::BasicBlock>(readTypeAndValue(&at));
      if (!block)
        fail(at, "expected a basic block");
      return block;
    }

    // A function's local values (LLParser's PerFunctionState).

    // The local value `name` of type `type` (getVal): defined, or a forward reference's placeholder, made here where there
    // is none (a block for a label, else an argument that belongs to no function).
    llvm::Value* localValue(const Name& name, llvm::Type* type, const char* at)
    {
      if (name.number >= 0)
        return numberedValue(uint32_t(name.number), type, at);
      if (name.text.empty())
        notRead(at, "an unnamed local value");
      bool made = false;
      LocalEntry& entry = locals.insert(name.text, name.hash, made);
      if (!made)
      {
        if (entry.value->getType() != type)
          fail(at, type->isLabelTy() ? quoted("%", name.text) + " is not a basic block"
                                     : quoted("%", name.text) + " defined with another type");
        return entry.value;
      }
      if (!type->isFirstClassType())
        fail(at, "invalid use of a non-first-class type");
      llvm::Value* placeholder = nullptr;
      if (type->isLabelTy())
        placeholder = llvm::BasicBlock::Create(context, ref(name.text), currentFunction);
      else
        placeholder = new llvm::Argument(type, ref(name.text));
      entry.value = placeholder;
      entry.forwardAt = at;
      forwardLocals++;
      if (placeholder->getName() != ref(name.text))
        fail(at, "name is too long which can result in name collisions, consider making the name shorter or increasing "
                 "-non-global-value-max-name-size");
      return placeholder;
    }

    // Defines the block that starts at p, labelled or not (parseBasicBlock's label, defineBB).
    llvm::BasicBlock* defineBlock()
    {
      skip();
      const char* at = p;
      std::string_view label;
      bool labelled = false;
      if (*p == '"')
      {
        const char* close = static_cast<const char*>(memchr(p + 1, '"', size_t(end - p - 1)));
        if (close && close[1] == ':')
        {
          label = unescape(std::string_view(p + 1, size_t(close - p - 1)));
          if (memchr(label.data(), 0, label.size()))
            fail(at, "Null bytes are not allowed in names");
          p = close + 2;
          labelled = true;
        }
      }
      else
      {
        const char* q = p;
        bool digits = true;
        for (; isNameChar(*q); q++)
          digits = digits && isDigit(*q);
        if (q != p && *q == ':')
        {
          if (digits)
          {
            uint64_t id = 0;
            for (const char* d = p; d != q; d++)
              if ((id = id * 10 + unsigned(*d - '0')) > UINT32_MAX)
                fail(at, "invalid value number (too large)!");
            if (id < nextLocalID)
              fail(at, "label expected to be numbered '" + std::to_string(nextLocalID) + "' or greater");
            p = q + 1;
            return defineNumberedBlock(uint32_t(id), at);
          }
          label = std::string_view(p, size_t(q - p));
          p = q + 1;
          labelled = true;
        }
      }
      llvm::BasicBlock* block = nullptr;
      if (!labelled)
        return defineNumberedBlock(nextLocalID, at);
      else
      {
        uint64_t hash = hashOf(label);
        bool made = false;
        LocalEntry& entry = locals.insert(label, hash, made);
        if (made)
        {
          block = llvm::BasicBlock::Create(context, ref(label), currentFunction);
          entry.value = block;
          if (block->getName() != ref(label))
            fail(at, "name is too long which can result in name collisions, consider making the name shorter or increasing "
                     "-non-global-value-max-name-size");
        }
        else
        {
          block = llvm::dyn_cast<llvm::BasicBlock>(entry.value);
          if (!block)
            fail(at, quoted("%", label) + " is not a basic block");
          if (!entry.forwardAt)
            notRead(at, "a second block labelled " + quoted("%", label));
          entry.forwardAt = nullptr;
          forwardLocals--;
        }
      }
      currentFunction->splice(currentFunction->end(), currentFunction, block->getIterator());
      return block;
    }

    // Names `instruction` `name` (setInstName), replacing a forward reference's placeholder of that name; `nameAt` is
    // null where the instruction has no name.
    void nameInstruction(llvm::Instruction* instruction, const Name& name, const char* nameAt)
    {
      if (instruction->getType()->isVoidTy())
      {
        if (nameAt)
          fail(nameAt, "instructions returning void cannot have a name");
        return;
      }
      if (!nameAt || name.number >= 0)
      {
        uint64_t id = nameAt ? uint64_t(name.number) : nextLocalID;
        if (id < nextLocalID)
          fail(nameAt, "instruction expected to be numbered '%" + std::to_string(nextLocalID) + "' or greater");
        if (llvm::Value* sentinel = takeForwardNumbered(uint32_t(id)))
        {
          if (sentinel->getType() != instruction->getType())
            fail(nameAt ? nameAt : p, "instruction forward referenced with another type");
          sentinel->replaceAllUsesWith(instruction);
          sentinel->deleteValue();
        }
        addNumbered(uint32_t(id), instruction);
        return;
      }
      bool made = false;
      LocalEntry& entry = locals.insert(name.text, name.hash, made);
      if (!made)
      {
        if (!entry.forwardAt)
          fail(nameAt, "multiple definition of local value named " + quoted("", name.text));
        llvm::Value* sentinel = entry.value;
        if (sentinel->getType() != instruction->getType())
          fail(nameAt, "instruction forward referenced with another type");
        sentinel->replaceAllUsesWith(instruction);
        sentinel->deleteValue();
        forwardLocals--;
      }
      entry.value = instruction;
      entry.forwardAt = nullptr;
      instruction->setName(ref(name.text));
      if (instruction->getName() != ref(name.text))
        fail(nameAt, "multiple definition of local value named " + quoted("", name.text));
    }

    // A function's numbered values (PerFunctionState's NumberedVals and ForwardRefValIDs): its arguments without a name,
    // its blocks without a label, its instructions without a name that have a value, and the ones the text numbers. (kpp
    // numbers few: its runtime's helpers'.)

    llvm::Value* numberedLocal(uint32_t id) { return id < numberedLocals.size() ? numberedLocals[id] : nullptr; }

    // Records `value` as numbered `id` (NumberedVals.add).
    void addNumbered(uint32_t id, llvm::Value* value)
    {
      if (id >= numberedLocals.size())
      {
        if (id >= MAX_LOCAL_ID)
          notRead(p, "a local value numbered " + std::to_string(id));
        numberedLocals.resize(std::max<size_t>(size_t(id) + 1, numberedLocals.size() * 2));
      }
      numberedLocals[id] = value;
      nextLocalID = id + 1;
    }

    // The forward reference's placeholder numbered `id`, taken out of the forward references; null where there is none.
    llvm::Value* takeForwardNumbered(uint32_t id)
    {
      for (size_t i = 0; i < forwardNumbered.size(); i++)
        if (forwardNumbered[i].id == id)
        {
          llvm::Value* value = forwardNumbered[i].value;
          forwardNumbered.erase(forwardNumbered.begin() + ptrdiff_t(i));
          return value;
        }
      return nullptr;
    }

    // The local value numbered `id` of type `type` (getVal(ID)): defined, or a forward reference's placeholder, made here
    // where there is none.
    llvm::Value* numberedValue(uint32_t id, llvm::Type* type, const char* at)
    {
      llvm::Value* value = numberedLocal(id);
      if (!value)
        for (ForwardNumbered& forward : forwardNumbered)
          if (forward.id == id)
            value = forward.value;
      if (value)
      {
        if (value->getType() != type)
          fail(at, type->isLabelTy() ? "'%" + std::to_string(id) + "' is not a basic block"
                                     : "'%" + std::to_string(id) + "' defined with another type");
        return value;
      }
      if (!type->isFirstClassType())
        fail(at, "invalid use of a non-first-class type");
      llvm::Value* placeholder = nullptr;
      if (type->isLabelTy())
        placeholder = llvm::BasicBlock::Create(context, "", currentFunction);
      else
        placeholder = new llvm::Argument(type);
      forwardNumbered.push_back({id, placeholder, at});
      return placeholder;
    }

    // Defines the block numbered `id` (defineBB without a name): a forward reference's placeholder, or a new block.
    llvm::BasicBlock* defineNumberedBlock(uint32_t id, const char* at)
    {
      llvm::BasicBlock* block = nullptr;
      if (llvm::Value* forward = takeForwardNumbered(id))
      {
        block = llvm::dyn_cast<llvm::BasicBlock>(forward);
        if (!block)
        {
          forwardNumbered.push_back({id, forward, at});
          fail(at, "'%" + std::to_string(id) + "' is not a basic block");
        }
      }
      else
        block = llvm::BasicBlock::Create(context, "", currentFunction);
      currentFunction->splice(currentFunction->end(), currentFunction, block->getIterator());
      addNumbered(id, block);
      return block;
    }

    // Undoes what a function's body that failed to read made (PerFunctionState's destructor): its forward references'
    // placeholders, other than blocks, replaced with poison and deleted; its debug records not yet inserted deleted.
    void abandonFunction()
    {
      for (llvm::DbgRecord* record : pendingRecords)
        record->deleteRecord();
      pendingRecords.clear();
      if (forwardLocals)
        locals.forEach([](std::string_view, LocalEntry& entry)
        {
          if (!entry.forwardAt || !entry.value || llvm::isa<llvm::BasicBlock>(entry.value))
            return;
          entry.value->replaceAllUsesWith(llvm::PoisonValue::get(entry.value->getType()));
          entry.value->deleteValue();
          entry.value = nullptr;
        });
      forwardLocals = 0;
      locals.clear();
      for (ForwardNumbered& forward : forwardNumbered)
        if (!llvm::isa<llvm::BasicBlock>(forward.value))
        {
          forward.value->replaceAllUsesWith(llvm::PoisonValue::get(forward.value->getType()));
          forward.value->deleteValue();
        }
      forwardNumbered.clear();
      numberedLocals.clear();
      nextLocalID = 0;
      currentFunction = nullptr;
    }

    // A function's body (parseFunctionBody), at its '{'.
    void readFunctionBody(llvm::Function& definition, const llvm::SmallVectorImpl<Argument>& arguments)
    {
      need('{', "expected '{' in function body");
      currentFunction = &definition;
      locals.clear();
      forwardLocals = 0;
      numberedLocals.clear();
      nextLocalID = 0;
      forwardNumbered.clear();
      llvm::Function::arg_iterator argumentValue = definition.arg_begin();
      for (const Argument& argument : arguments)
      {
        if (!argument.name.text.empty())
        {
          bool made = false;
          LocalEntry& entry = locals.insert(argument.name.text, argument.name.hash, made);
          entry.value = &*argumentValue;
          entry.forwardAt = nullptr;
        }
        else
          addNumbered(uint32_t(argument.name.number), &*argumentValue);
        ++argumentValue;
      }
      skip();
      if (*p == '}' || peekWord() == "uselistorder")
        fail(p, "function body requires at least one basic block");
      while (peek() != '}')
      {
        if (p == end)
          fail(p, "found end of file when expecting more instructions");
        if (peekWord() == "uselistorder")
          notRead(p, "a uselistorder directive");
        readBlock();
      }
      p++;
      if (forwardLocals)
      {
        const char* firstAt = nullptr;
        std::string_view firstName;
        locals.forEach([&](std::string_view name, LocalEntry& entry)
        {
          if (entry.forwardAt && (!firstAt || entry.forwardAt < firstAt))
          {
            firstAt = entry.forwardAt;
            firstName = name;
          }
        });
        fail(firstAt, "use of undefined value " + quoted("%", firstName));
      }
      if (!forwardNumbered.empty())
      {
        auto first = std::min_element(forwardNumbered.begin(), forwardNumbered.end(),
                                      [](const ForwardNumbered& a, const ForwardNumbered& b) { return a.id < b.id; });
        fail(first->at, "use of undefined value '%" + std::to_string(first->id) + "'");
      }
      currentFunction = nullptr;
    }

    // A block (parseBasicBlock): its label, its debug records and instructions, up to its terminator.
    void readBlock()
    {
      llvm::BasicBlock* block = defineBlock();
      llvm::Instruction* instruction = nullptr;
      do
      {
        while (peek() == '#')
        {
          if (!seenDebugRecords)
            module.setNewDbgInfoFormatFlag(true);
          seenDebugRecords = true;
          p++;
          pendingRecords.push_back(readDebugRecord());
        }
        skip();
        const char* nameAt = nullptr;
        Name name;
        if (*p == '%')
        {
          nameAt = p;
          name = readName();
          if (name.number < 0 && name.text.empty())
            notRead(nameAt, "an instruction named \"\"");
          need('=', name.number >= 0 ? "expected '=' after instruction id" : "expected '=' after instruction name");
        }
        Ending ending = Ending::Normal;
        instruction = readInstruction(ending);
        instruction->insertInto(block, block->end());
        if (ending == Ending::ExtraComma || eat(','))
          readInstructionAttachments(*instruction);
        nameInstruction(instruction, name, nameAt);
        for (llvm::DbgRecord* record : pendingRecords)
          block->insertDbgRecordBefore(record, instruction->getIterator());
        pendingRecords.clear();
      } while (!instruction->isTerminator());
    }

    // An instruction's attachments after its ',' (parseInstructionMetadata).
    void readInstructionAttachments(llvm::Instruction& instruction)
    {
      do
      {
        skip();
        if (*p != '!' || !isMetadataNameStart(p[1]))
          fail(p, "expected metadata after comma");
        const char* at = p;
        unsigned kind = 0;
        llvm::MDNode* node = readAttachment(kind);
        if (kind == llvm::LLVMContext::MD_DIAssignID || kind == llvm::LLVMContext::MD_tbaa)
          notRead(at, "a !DIAssignID or !tbaa attachment");
        instruction.setMetadata(kind, node);
      } while (eat(','));
    }

    // Instructions (LLParser's parseInstruction and what it calls).

    // Fast-math flags (EatFastMathFlagsIfPresent).
    llvm::FastMathFlags readFastMathFlags()
    {
      llvm::FastMathFlags flags;
      for (;;)
      {
        std::string_view word = peekWord();
        if (word == "fast")
          flags.setFast();
        else if (word == "nnan")
          flags.setNoNaNs();
        else if (word == "ninf")
          flags.setNoInfs();
        else if (word == "nsz")
          flags.setNoSignedZeros();
        else if (word == "arcp")
          flags.setAllowReciprocal();
        else if (word == "contract")
          flags.setAllowContract(true);
        else if (word == "reassoc")
          flags.setAllowReassoc();
        else if (word == "afn")
          flags.setApproxFunc();
        else
          return flags;
        p += word.size();
      }
    }

    // `, align N` (each time it is there), or the ',' before attachments (parseOptionalCommaAlign).
    llvm::MaybeAlign readOptionalCommaAlign(Ending& ending)
    {
      llvm::MaybeAlign alignment;
      while (eat(','))
      {
        skip();
        if (*p == '!' && isMetadataNameStart(p[1]))
        {
          ending = Ending::ExtraComma;
          return alignment;
        }
        if (peekWord() != "align")
          fail(p, "expected metadata or 'align'");
        alignment = readAlignment(false);
      }
      return alignment;
    }

    // `syncscope("name")` and an ordering (parseScopeAndOrdering), or none where the access is not atomic.
    void readScopeAndOrdering(bool isAtomic, llvm::SyncScope::ID& scope, llvm::AtomicOrdering& ordering)
    {
      if (!isAtomic)
        return;
      scope = llvm::SyncScope::System;
      if (eatWord("syncscope"))
      {
        need('(', "Expected '(' in syncscope");
        std::string_view name = readString("Expected synchronization scope name");
        need(')', "Expected ')' in syncscope");
        scope = context.getOrInsertSyncScopeID(ref(name));
      }
      ordering = readOrdering();
    }

    llvm::AtomicOrdering readOrdering()
    {
      std::string_view word = takeWord();
      if (word == "unordered")
        return llvm::AtomicOrdering::Unordered;
      if (word == "monotonic")
        return llvm::AtomicOrdering::Monotonic;
      if (word == "acquire")
        return llvm::AtomicOrdering::Acquire;
      if (word == "release")
        return llvm::AtomicOrdering::Release;
      if (word == "acq_rel")
        return llvm::AtomicOrdering::AcquireRelease;
      if (word == "seq_cst")
        return llvm::AtomicOrdering::SequentiallyConsistent;
      fail(p, "Expected ordering on atomic instruction");
    }

    // `, N` indices of extractvalue and insertvalue (parseIndexList).
    void readIndexList(llvm::SmallVectorImpl<unsigned>& indices, Ending& ending)
    {
      if (peek() != ',')
        fail(p, "expected ',' as start of index list");
      while (eat(','))
      {
        skip();
        if (*p == '!' && isMetadataNameStart(p[1]))
        {
          if (indices.empty())
            fail(p, "expected index");
          ending = Ending::ExtraComma;
          return;
        }
        indices.push_back(readUInt32());
      }
    }

    // The instruction at p, made (parseInstruction): not yet in its block.
    llvm::Instruction* readInstruction(Ending& ending)
    {
      skip();
      const char* at = p;
      if (p == end)
        fail(at, "found end of file when expecting more instructions");
      std::string_view word = takeWord();
      switch (word.empty() ? 0 : word[0])
      {
        case 'a':
          if (word == "alloca")
            return readAlloca(ending);
          if (word == "add")
            return readWrappingBinary(llvm::Instruction::Add);
          if (word == "and")
            return readLogical(llvm::Instruction::And);
          if (word == "ashr")
            return readExactBinary(llvm::Instruction::AShr);
          if (word == "atomicrmw")
            return readAtomicRMW(ending);
          if (word == "addrspacecast")
            return readCast(llvm::Instruction::AddrSpaceCast);
          break;
        case 'b':
          if (word == "br")
            return readBranch();
          if (word == "bitcast")
            return readCast(llvm::Instruction::BitCast);
          break;
        case 'c':
          if (word == "call")
            return readCall(llvm::CallInst::TCK_None, at);
          if (word == "cmpxchg")
            return readCmpXchg(ending);
          if (word == "cleanuppad")
            return readCleanupPad();
          if (word == "cleanupret")
            return readCleanupRet();
          if (word == "catchswitch")
            return readCatchSwitch();
          if (word == "catchpad")
            return readCatchPad();
          if (word == "catchret")
            return readCatchRet();
          if (word == "callbr")
            notRead(at, "callbr");
          break;
        case 'e':
          if (word == "extractvalue")
            return readExtractValue(ending);
          if (word == "extractelement")
            return readExtractElement();
          break;
        case 'f':
          if (word == "fadd")
            return readFloatBinary(llvm::Instruction::FAdd);
          if (word == "fsub")
            return readFloatBinary(llvm::Instruction::FSub);
          if (word == "fmul")
            return readFloatBinary(llvm::Instruction::FMul);
          if (word == "fdiv")
            return readFloatBinary(llvm::Instruction::FDiv);
          if (word == "frem")
            return readFloatBinary(llvm::Instruction::FRem);
          if (word == "fneg")
            return readFloatNegation();
          if (word == "fcmp")
          {
            llvm::FastMathFlags flags = readFastMathFlags();
            llvm::Instruction* instruction = readCompare(llvm::Instruction::FCmp);
            if (flags.any())
              instruction->setFastMathFlags(flags);
            return instruction;
          }
          if (word == "fpext")
            return readCast(llvm::Instruction::FPExt);
          if (word == "fptrunc")
            return readCast(llvm::Instruction::FPTrunc);
          if (word == "fptosi")
            return readCast(llvm::Instruction::FPToSI);
          if (word == "fptoui")
            return readCast(llvm::Instruction::FPToUI);
          if (word == "fence")
            return readFence();
          if (word == "freeze")
            return new llvm::FreezeInst(readTypeAndValue());
          break;
        case 'g':
          if (word == "getelementptr")
            return readGetElementPtr(ending);
          break;
        case 'i':
          if (word == "icmp")
            return readCompare(llvm::Instruction::ICmp);
          if (word == "invoke")
            return readInvoke(at);
          if (word == "insertvalue")
            return readInsertValue(ending);
          if (word == "inttoptr")
            return readCast(llvm::Instruction::IntToPtr);
          if (word == "insertelement")
            return readInsertElement();
          if (word == "indirectbr")
            return readIndirectBranch();
          break;
        case 'l':
          if (word == "load")
            return readLoad(ending);
          if (word == "landingpad")
            return readLandingPad();
          if (word == "lshr")
            return readExactBinary(llvm::Instruction::LShr);
          break;
        case 'm':
          if (word == "mul")
            return readWrappingBinary(llvm::Instruction::Mul);
          if (word == "musttail")
            return readCall(llvm::CallInst::TCK_MustTail, at);
          break;
        case 'n':
          if (word == "notail")
            return readCall(llvm::CallInst::TCK_NoTail, at);
          break;
        case 'o':
          if (word == "or")
          {
            bool disjoint = eatWord("disjoint");
            llvm::Instruction* instruction = readLogical(llvm::Instruction::Or);
            if (disjoint)
              llvm::cast<llvm::PossiblyDisjointInst>(instruction)->setIsDisjoint(true);
            return instruction;
          }
          break;
        case 'p':
          if (word == "phi")
            return readPhi(at, ending);
          if (word == "ptrtoint")
            return readCast(llvm::Instruction::PtrToInt);
          break;
        case 'r':
          if (word == "ret")
            return readReturn();
          if (word == "resume")
            return llvm::ResumeInst::Create(readTypeAndValue());
          break;
        case 's':
          if (word == "store")
            return readStore(ending);
          if (word == "sub")
            return readWrappingBinary(llvm::Instruction::Sub);
          if (word == "sext")
            return readCast(llvm::Instruction::SExt);
          if (word == "select")
            return readSelect(at);
          if (word == "sdiv")
            return readExactBinary(llvm::Instruction::SDiv);
          if (word == "srem")
            return readArithmetic(llvm::Instruction::SRem, false);
          if (word == "shl")
            return readWrappingBinary(llvm::Instruction::Shl);
          if (word == "switch")
            return readSwitch();
          if (word == "sitofp")
            return readCast(llvm::Instruction::SIToFP);
          if (word == "shufflevector")
            return readShuffleVector();
          break;
        case 't':
          if (word == "tail")
            return readCall(llvm::CallInst::TCK_Tail, at);
          if (word == "trunc")
          {
            bool noUnsignedWrap = eatWord("nuw");
            bool noSignedWrap = eatWord("nsw");
            if (!noUnsignedWrap)
              noUnsignedWrap = eatWord("nuw");
            llvm::Instruction* instruction = readCast(llvm::Instruction::Trunc);
            if (noUnsignedWrap)
              llvm::cast<llvm::TruncInst>(instruction)->setHasNoUnsignedWrap(true);
            if (noSignedWrap)
              llvm::cast<llvm::TruncInst>(instruction)->setHasNoSignedWrap(true);
            return instruction;
          }
          break;
        case 'u':
          if (word == "unreachable")
            return new llvm::UnreachableInst(context);
          if (word == "udiv")
            return readExactBinary(llvm::Instruction::UDiv);
          if (word == "urem")
            return readArithmetic(llvm::Instruction::URem, false);
          if (word == "uitofp")
            return readNonNegativeCast(llvm::Instruction::UIToFP);
          break;
        case 'v':
          if (word == "va_arg")
          {
            llvm::Value* list = readTypeAndValue();
            need(',', "expected ',' after vaarg operand");
            skip();
            const char* typeAt = p;
            llvm::Type* type = readType();
            if (!type->isFirstClassType())
              fail(typeAt, "va_arg requires operand with first class type");
            return new llvm::VAArgInst(list, type);
          }
          break;
        case 'x':
          if (word == "xor")
            return readLogical(llvm::Instruction::Xor);
          break;
        case 'z':
          if (word == "zext")
            return readNonNegativeCast(llvm::Instruction::ZExt);
          break;
        default:
          break;
      }
      fail(at, "expected instruction opcode");
    }

    llvm::Instruction* readReturn()
    {
      skip();
      const char* at = p;
      llvm::Type* type = readType(true);
      llvm::Type* resultType = currentFunction->getReturnType();
      if (type->isVoidTy())
      {
        if (!resultType->isVoidTy())
          fail(at, "value doesn't match function result type");
        return llvm::ReturnInst::Create(context);
      }
      llvm::Value* value = readValue(type, true);
      if (resultType != value->getType())
        fail(at, "value doesn't match function result type");
      return llvm::ReturnInst::Create(context, value);
    }

    llvm::Instruction* readBranch()
    {
      const char* at = nullptr;
      llvm::Value* first = readTypeAndValue(&at);
      if (auto* block = llvm::dyn_cast<llvm::BasicBlock>(first))
        return llvm::BranchInst::Create(block);
      if (first->getType() != llvm::Type::getInt1Ty(context))
        fail(at, "branch condition must have 'i1' type");
      need(',', "expected ',' after branch condition");
      llvm::BasicBlock* ifTrue = readTypeAndBlock();
      need(',', "expected ',' after true destination");
      llvm::BasicBlock* ifFalse = readTypeAndBlock();
      return llvm::BranchInst::Create(ifTrue, ifFalse, first);
    }

    llvm::Instruction* readSwitch()
    {
      const char* at = nullptr;
      llvm::Value* condition = readTypeAndValue(&at);
      need(',', "expected ',' after switch condition");
      llvm::BasicBlock* defaultBlock = readTypeAndBlock();
      need('[', "expected '[' with switch table");
      if (!condition->getType()->isIntegerTy())
        fail(at, "switch condition must have integer type");
      llvm::SmallPtrSet<llvm::Value*, 32> seen;
      llvm::SmallVector<std::pair<llvm::ConstantInt*, llvm::BasicBlock*>, 32> table;
      while (peek() != ']')
      {
        const char* caseAt = nullptr;
        llvm::Value* value = readTypeAndValue(&caseAt);
        need(',', "expected ',' after case value");
        llvm::BasicBlock* destination = readTypeAndBlock();
        if (!seen.insert(value).second)
          fail(caseAt, "duplicate case value in switch");
        if (!llvm::isa<llvm::ConstantInt>(value))
          fail(caseAt, "case value is not a constant integer");
        table.push_back({llvm::cast<llvm::ConstantInt>(value), destination});
      }
      p++;
      llvm::SwitchInst* instruction = llvm::SwitchInst::Create(condition, defaultBlock, unsigned(table.size()));
      for (auto& [value, destination] : table)
        instruction->addCase(value, destination);
      return instruction;
    }

    llvm::Instruction* readIndirectBranch()
    {
      const char* at = nullptr;
      llvm::Value* address = readTypeAndValue(&at);
      need(',', "expected ',' after indirectbr address");
      need('[', "expected '[' with indirectbr");
      if (!address->getType()->isPointerTy())
        fail(at, "indirectbr address must have pointer type");
      llvm::SmallVector<llvm::BasicBlock*, 16> destinations;
      if (peek() != ']')
        do
          destinations.push_back(readTypeAndBlock());
        while (eat(','));
      need(']', "expected ']' at end of block list");
      llvm::IndirectBrInst* instruction = llvm::IndirectBrInst::Create(address, unsigned(destinations.size()));
      for (llvm::BasicBlock* destination : destinations)
        instruction->addDestination(destination);
      return instruction;
    }

    // A call's or an invoke's callee, read before its arguments and made a value after them (parseValID).
    Callee readCallee()
    {
      skip();
      Callee callee;
      callee.at = p;
      if (*p == '@' || *p == '%')
      {
        callee.kind = *p == '@' ? Callee::Kind::Global : Callee::Kind::Local;
        callee.name = readName();
        return callee;
      }
      if (eatWord("null"))
      {
        callee.kind = Callee::Kind::Null;
        return callee;
      }
      if (!eatWord("asm"))
        notRead(p, "a callee other than a global, a local value, inline asm or null");
      callee.kind = Callee::Kind::InlineAsm;
      if (eatWord("sideeffect"))
        callee.asmFlags |= 1;
      if (eatWord("alignstack"))
        callee.asmFlags |= 2;
      if (eatWord("inteldialect"))
        callee.asmFlags |= 4;
      if (eatWord("unwind"))
        callee.asmFlags |= 8;
      callee.assembly = std::string(readString());
      need(',', "expected comma in inline asm expression");
      callee.constraints = std::string(readString("expected constraint string"));
      return callee;
    }

    // The callee's value, of type `type` (convertValIDToValue).
    llvm::Value* calleeValue(const Callee& callee, llvm::FunctionType* functionType, unsigned addressSpace)
    {
      llvm::PointerType* pointerType = llvm::PointerType::get(functionType, addressSpace);
      switch (callee.kind)
      {
        case Callee::Kind::Global:
          return globalValue(callee.name, pointerType, callee.at);
        case Callee::Kind::Local:
          if (!currentFunction)
            fail(callee.at, "invalid use of function-local name");
          return localValue(callee.name, pointerType, callee.at);
        case Callee::Kind::Null:
          return llvm::ConstantPointerNull::get(pointerType);
        case Callee::Kind::InlineAsm:
          if (llvm::Error error = llvm::InlineAsm::verify(functionType, callee.constraints))
            fail(callee.at, llvm::toString(std::move(error)));
          return llvm::InlineAsm::get(functionType, callee.assembly, callee.constraints, callee.asmFlags & 1,
                                      (callee.asmFlags >> 1) & 1,
                                      llvm::InlineAsm::AsmDialect((callee.asmFlags >> 2) & 1), (callee.asmFlags >> 3) & 1);
      }
      return nullptr;
    }

    // A call's arguments (parseParameterList).
    void readParameterList(llvm::SmallVectorImpl<Parameter>& parameters, bool isMustTail, bool inVarArgsFunction)
    {
      need('(', "expected '(' in call");
      while (peek() != ')')
      {
        if (!parameters.empty())
          need(',', "expected ',' in argument list");
        skip();
        if (p[0] == '.' && p[1] == '.' && p[2] == '.')
        {
          if (!isMustTail)
            fail(p, "unexpected ellipsis in argument list for non-musttail call");
          if (!inVarArgsFunction)
            fail(p, "unexpected ellipsis in argument list for musttail call in non-varargs function");
          p += 3;
          need(')', "expected ')' at end of argument list");
          return;
        }
        Parameter parameter{};
        parameter.at = p;
        parameter.type = readType();
        llvm::AttrBuilder attributes(context);
        if (parameter.type->isMetadataTy())
          parameter.value = llvm::MetadataAsValue::get(context, readMetadata(true));
        else
        {
          readParameterAttributes(attributes, true);
          parameter.value = readValue(parameter.type, true);
        }
        parameter.attributes = llvm::AttributeSet::get(context, attributes);
        parameters.push_back(parameter);
      }
      if (isMustTail && inVarArgsFunction)
        fail(p, "expected '...' at end of argument list for musttail call in varargs function");
      p++;
    }

    // `[ "tag"(T v, ...), ... ]` (parseOptionalOperandBundles).
    void readOptionalOperandBundles(llvm::SmallVectorImpl<llvm::OperandBundleDef>& bundles)
    {
      skip();
      const char* at = p;
      if (!eat('['))
        return;
      while (peek() != ']')
      {
        if (!bundles.empty())
          need(',', "expected ',' in input list");
        std::string tag(readString());
        need('(', "expected '(' in operand bundle");
        std::vector<llvm::Value*> inputs;
        while (peek() != ')')
        {
          if (!inputs.empty())
            need(',', "expected ',' in input list");
          inputs.push_back(readTypeAndValue());
        }
        bundles.emplace_back(std::move(tag), std::move(inputs));
        p++;
      }
      if (bundles.empty())
        fail(at, "operand bundle set must not be empty");
      p++;
    }

    // The function type a call's result type and arguments give (resolveFunctionType): the type written, where it is a
    // function's, else the result's with the arguments' types.
    llvm::FunctionType* resolveFunctionType(llvm::Type* result, const llvm::SmallVectorImpl<Parameter>& parameters,
                                            const char* at)
    {
      if (auto* functionType = llvm::dyn_cast<llvm::FunctionType>(result))
        return functionType;
      std::vector<llvm::Type*> parameterTypes;
      for (const Parameter& parameter : parameters)
        parameterTypes.push_back(parameter.value->getType());
      if (!llvm::FunctionType::isValidReturnType(result))
        fail(at, "Invalid result type for LLVM function");
      return llvm::FunctionType::get(result, parameterTypes, false);
    }

    // The arguments, checked against the function type, and their attributes.
    void checkArguments(llvm::FunctionType* type, const llvm::SmallVectorImpl<Parameter>& parameters, const char* at,
                        llvm::SmallVectorImpl<llvm::Value*>& arguments, llvm::SmallVectorImpl<llvm::AttributeSet>& attributes)
    {
      llvm::FunctionType::param_iterator expected = type->param_begin();
      llvm::FunctionType::param_iterator expectedEnd = type->param_end();
      for (const Parameter& parameter : parameters)
      {
        llvm::Type* expectedType = nullptr;
        if (expected != expectedEnd)
          expectedType = *expected++;
        else if (!type->isVarArg())
          fail(parameter.at, "too many arguments specified");
        if (expectedType && expectedType != parameter.value->getType())
          fail(parameter.at, "argument is not of expected type");
        arguments.push_back(parameter.value);
        attributes.push_back(parameter.attributes);
      }
      if (expected != expectedEnd)
        fail(at, "not enough parameters specified for call");
    }

    // Whether `name` is an old debug intrinsic's (isOldDbgFormatIntrinsic).
    static bool isOldDebugIntrinsic(std::string_view name)
    {
      if (name.substr(0, 9) != "llvm.dbg.")
        return false;
      llvm::Intrinsic::ID id = llvm::Function::lookupIntrinsicID(ref(name));
      return id == llvm::Intrinsic::dbg_declare || id == llvm::Intrinsic::dbg_value || id == llvm::Intrinsic::dbg_assign;
    }

    llvm::Instruction* readCall(llvm::CallInst::TailCallKind tailKind, const char* at)
    {
      if (tailKind != llvm::CallInst::TCK_None)
        needWord("call", "expected 'tail call', 'musttail call', or 'notail call'");
      llvm::FastMathFlags fastMath = readFastMathFlags();
      unsigned callingConvention = readOptionalCallingConvention();
      llvm::AttrBuilder resultAttributes(context);
      readParameterAttributes(resultAttributes, false);
      unsigned addressSpace = readOptionalAddressSpace(module.getDataLayout().getProgramAddressSpace());
      skip();
      const char* resultAt = p;
      llvm::Type* result = readType(true);
      Callee callee = readCallee();
      llvm::SmallVector<Parameter, 16> parameters;
      readParameterList(parameters, tailKind == llvm::CallInst::TCK_MustTail, currentFunction->isVarArg());
      llvm::AttrBuilder functionAttributes(context);
      std::vector<unsigned> groups;
      readFunctionAttributes(functionAttributes, &groups, false);
      llvm::SmallVector<llvm::OperandBundleDef, 2> bundles;
      readOptionalOperandBundles(bundles);
      llvm::FunctionType* type = resolveFunctionType(result, parameters, resultAt);
      llvm::Value* calleeV = calleeValue(callee, type, addressSpace);
      llvm::SmallVector<llvm::Value*, 8> arguments;
      llvm::SmallVector<llvm::AttributeSet, 8> argumentAttributes;
      checkArguments(type, parameters, at, arguments, argumentAttributes);
      llvm::AttributeList attributes =
        llvm::AttributeList::get(context, llvm::AttributeSet::get(context, functionAttributes),
                                 llvm::AttributeSet::get(context, resultAttributes), argumentAttributes);
      llvm::CallInst* call = llvm::CallInst::Create(type, calleeV, arguments, bundles);
      call->setTailCallKind(tailKind);
      call->setCallingConv(callingConvention);
      if (fastMath.any())
      {
        if (!llvm::isa<llvm::FPMathOperator>(call))
        {
          call->deleteValue();
          fail(at, "fast-math-flags specified for call without floating-point scalar or vector return type");
        }
        call->setFastMathFlags(fastMath);
      }
      if (callee.kind == Callee::Kind::Global && isOldDebugIntrinsic(callee.name.text))
      {
        call->deleteValue();
        notRead(at, "a call of an old debug intrinsic (" + std::string(callee.name.text) + ")");
      }
      call->setAttributes(attributes);
      if (!groups.empty())
        groupReferences.push_back({call, std::move(groups)});
      return call;
    }

    llvm::Instruction* readInvoke(const char* at)
    {
      unsigned callingConvention = readOptionalCallingConvention();
      llvm::AttrBuilder resultAttributes(context);
      readParameterAttributes(resultAttributes, false);
      unsigned addressSpace = readOptionalAddressSpace(module.getDataLayout().getProgramAddressSpace());
      skip();
      const char* resultAt = p;
      llvm::Type* result = readType(true);
      Callee callee = readCallee();
      llvm::SmallVector<Parameter, 16> parameters;
      readParameterList(parameters, false, false);
      llvm::AttrBuilder functionAttributes(context);
      std::vector<unsigned> groups;
      readFunctionAttributes(functionAttributes, &groups, false);
      llvm::SmallVector<llvm::OperandBundleDef, 2> bundles;
      readOptionalOperandBundles(bundles);
      needWord("to", "expected 'to' in invoke");
      llvm::BasicBlock* normal = readTypeAndBlock();
      needWord("unwind", "expected 'unwind' in invoke");
      llvm::BasicBlock* unwind = readTypeAndBlock();
      llvm::FunctionType* type = resolveFunctionType(result, parameters, resultAt);
      llvm::Value* calleeV = calleeValue(callee, type, addressSpace);
      llvm::SmallVector<llvm::Value*, 8> arguments;
      llvm::SmallVector<llvm::AttributeSet, 8> argumentAttributes;
      checkArguments(type, parameters, at, arguments, argumentAttributes);
      llvm::AttributeList attributes =
        llvm::AttributeList::get(context, llvm::AttributeSet::get(context, functionAttributes),
                                 llvm::AttributeSet::get(context, resultAttributes), argumentAttributes);
      llvm::InvokeInst* invoke = llvm::InvokeInst::Create(type, calleeV, normal, unwind, arguments, bundles);
      invoke->setCallingConv(callingConvention);
      invoke->setAttributes(attributes);
      if (!groups.empty())
        groupReferences.push_back({invoke, std::move(groups)});
      return invoke;
    }

    // A catchpad's or a cleanuppad's arguments (parseExceptionArgs).
    void readExceptionArguments(llvm::SmallVectorImpl<llvm::Value*>& arguments)
    {
      need('[', "expected '[' in catchpad/cleanuppad");
      while (peek() != ']')
      {
        if (!arguments.empty())
          need(',', "expected ',' in argument list");
        llvm::Type* type = readType();
        if (type->isMetadataTy())
          arguments.push_back(llvm::MetadataAsValue::get(context, readMetadata(true)));
        else
          arguments.push_back(readValue(type, true));
      }
      p++;
    }

    // `within` a pad's scope: `none` or a local token (catchswitch, catchpad, cleanuppad).
    llvm::Value* readPadScope(bool allowNone, const char* message)
    {
      needWord("within", "expected 'within'");
      skip();
      if (*p != '%' && !(allowNone && peekWord() == "none"))
        fail(p, message);
      return readValue(llvm::Type::getTokenTy(context), true);
    }

    // `unwind to caller` or `unwind label %x` (null for the caller).
    llvm::BasicBlock* readUnwindDestination(const char* message)
    {
      needWord("unwind", message);
      if (eatWord("to"))
      {
        needWord("caller", "expected 'caller'");
        return nullptr;
      }
      return readTypeAndBlock();
    }

    llvm::Instruction* readCleanupRet()
    {
      needWord("from", "expected 'from' after cleanupret");
      llvm::Value* pad = readValue(llvm::Type::getTokenTy(context), true);
      llvm::BasicBlock* unwind = readUnwindDestination("expected 'unwind' in cleanupret");
      return llvm::CleanupReturnInst::Create(pad, unwind);
    }

    llvm::Instruction* readCatchRet()
    {
      needWord("from", "expected 'from' after catchret");
      llvm::Value* pad = readValue(llvm::Type::getTokenTy(context), true);
      needWord("to", "expected 'to' in catchret");
      llvm::BasicBlock* destination = readTypeAndBlock();
      return llvm::CatchReturnInst::Create(pad, destination);
    }

    llvm::Instruction* readCatchSwitch()
    {
      llvm::Value* parent = readPadScope(true, "expected scope value for catchswitch");
      need('[', "expected '[' with catchswitch labels");
      llvm::SmallVector<llvm::BasicBlock*, 32> handlers;
      do
        handlers.push_back(readTypeAndBlock());
      while (eat(','));
      need(']', "expected ']' after catchswitch labels");
      llvm::BasicBlock* unwind = readUnwindDestination("expected 'unwind' after catchswitch scope");
      llvm::CatchSwitchInst* instruction = llvm::CatchSwitchInst::Create(parent, unwind, unsigned(handlers.size()));
      for (llvm::BasicBlock* handler : handlers)
        instruction->addHandler(handler);
      return instruction;
    }

    llvm::Instruction* readCatchPad()
    {
      llvm::Value* catchSwitch = readPadScope(false, "expected scope value for catchpad");
      llvm::SmallVector<llvm::Value*, 8> arguments;
      readExceptionArguments(arguments);
      return llvm::CatchPadInst::Create(catchSwitch, arguments);
    }

    llvm::Instruction* readCleanupPad()
    {
      llvm::Value* parent = readPadScope(true, "expected scope value for cleanuppad");
      llvm::SmallVector<llvm::Value*, 8> arguments;
      readExceptionArguments(arguments);
      return llvm::CleanupPadInst::Create(parent, arguments);
    }

    llvm::Instruction* readFloatNegation()
    {
      llvm::FastMathFlags flags = readFastMathFlags();
      const char* at = nullptr;
      llvm::Value* operand = readTypeAndValue(&at);
      if (!operand->getType()->isFPOrFPVectorTy())
        fail(at, "invalid operand type for instruction");
      llvm::Instruction* instruction = llvm::UnaryOperator::Create(llvm::Instruction::FNeg, operand);
      if (flags.any())
        instruction->setFastMathFlags(flags);
      return instruction;
    }

    // An arithmetic instruction's operands, and the instruction (parseArithmetic).
    llvm::Instruction* readArithmetic(unsigned operation, bool isFloat)
    {
      const char* at = nullptr;
      llvm::Value* left = readTypeAndValue(&at);
      need(',', "expected ',' in arithmetic operation");
      llvm::Value* right = readValue(left->getType(), true);
      if (isFloat ? !left->getType()->isFPOrFPVectorTy() : !left->getType()->isIntOrIntVectorTy())
        fail(at, "invalid operand type for instruction");
      return llvm::BinaryOperator::Create(llvm::Instruction::BinaryOps(operation), left, right);
    }

    // add, sub, mul, shl: `nuw`, `nsw` (in either order).
    llvm::Instruction* readWrappingBinary(unsigned operation)
    {
      bool noUnsignedWrap = eatWord("nuw");
      bool noSignedWrap = eatWord("nsw");
      if (!noUnsignedWrap)
        noUnsignedWrap = eatWord("nuw");
      llvm::Instruction* instruction = readArithmetic(operation, false);
      if (noUnsignedWrap)
        llvm::cast<llvm::BinaryOperator>(instruction)->setHasNoUnsignedWrap(true);
      if (noSignedWrap)
        llvm::cast<llvm::BinaryOperator>(instruction)->setHasNoSignedWrap(true);
      return instruction;
    }

    // sdiv, udiv, lshr, ashr: `exact`.
    llvm::Instruction* readExactBinary(unsigned operation)
    {
      bool exact = eatWord("exact");
      llvm::Instruction* instruction = readArithmetic(operation, false);
      if (exact)
        llvm::cast<llvm::BinaryOperator>(instruction)->setIsExact(true);
      return instruction;
    }

    llvm::Instruction* readFloatBinary(unsigned operation)
    {
      llvm::FastMathFlags flags = readFastMathFlags();
      llvm::Instruction* instruction = readArithmetic(operation, true);
      if (flags.any())
        instruction->setFastMathFlags(flags);
      return instruction;
    }

    llvm::Instruction* readLogical(unsigned operation)
    {
      const char* at = nullptr;
      llvm::Value* left = readTypeAndValue(&at);
      need(',', "expected ',' in logical operation");
      llvm::Value* right = readValue(left->getType(), true);
      if (!left->getType()->isIntOrIntVectorTy())
        fail(at, "instruction requires integer or integer vector operands");
      return llvm::BinaryOperator::Create(llvm::Instruction::BinaryOps(operation), left, right);
    }

    llvm::Instruction* readCompare(unsigned operation)
    {
      std::string_view word = takeWord();
      llvm::CmpInst::Predicate predicate = llvm::CmpInst::BAD_ICMP_PREDICATE;
      if (operation == llvm::Instruction::FCmp)
      {
        static const struct
        {
          const char* word;
          llvm::CmpInst::Predicate predicate;
        } predicates[] = {
          {"oeq", llvm::CmpInst::FCMP_OEQ}, {"one", llvm::CmpInst::FCMP_ONE}, {"olt", llvm::CmpInst::FCMP_OLT},
          {"ogt", llvm::CmpInst::FCMP_OGT}, {"ole", llvm::CmpInst::FCMP_OLE}, {"oge", llvm::CmpInst::FCMP_OGE},
          {"ord", llvm::CmpInst::FCMP_ORD}, {"uno", llvm::CmpInst::FCMP_UNO}, {"ueq", llvm::CmpInst::FCMP_UEQ},
          {"une", llvm::CmpInst::FCMP_UNE}, {"ult", llvm::CmpInst::FCMP_ULT}, {"ugt", llvm::CmpInst::FCMP_UGT},
          {"ule", llvm::CmpInst::FCMP_ULE}, {"uge", llvm::CmpInst::FCMP_UGE}, {"true", llvm::CmpInst::FCMP_TRUE},
          {"false", llvm::CmpInst::FCMP_FALSE},
        };
        for (const auto& candidate : predicates)
          if (word == candidate.word)
            predicate = candidate.predicate;
        if (predicate == llvm::CmpInst::BAD_ICMP_PREDICATE)
          fail(p, "expected fcmp predicate (e.g. 'oeq')");
      }
      else
      {
        static const struct
        {
          const char* word;
          llvm::CmpInst::Predicate predicate;
        } predicates[] = {
          {"eq", llvm::CmpInst::ICMP_EQ}, {"ne", llvm::CmpInst::ICMP_NE}, {"slt", llvm::CmpInst::ICMP_SLT},
          {"sgt", llvm::CmpInst::ICMP_SGT}, {"sle", llvm::CmpInst::ICMP_SLE}, {"sge", llvm::CmpInst::ICMP_SGE},
          {"ult", llvm::CmpInst::ICMP_ULT}, {"ugt", llvm::CmpInst::ICMP_UGT}, {"ule", llvm::CmpInst::ICMP_ULE},
          {"uge", llvm::CmpInst::ICMP_UGE},
        };
        for (const auto& candidate : predicates)
          if (word == candidate.word)
            predicate = candidate.predicate;
        if (predicate == llvm::CmpInst::BAD_ICMP_PREDICATE)
          fail(p, "expected icmp predicate (e.g. 'eq')");
      }
      const char* at = nullptr;
      llvm::Value* left = readTypeAndValue(&at);
      need(',', "expected ',' after compare value");
      llvm::Value* right = readValue(left->getType(), true);
      if (operation == llvm::Instruction::FCmp)
      {
        if (!left->getType()->isFPOrFPVectorTy())
          fail(at, "fcmp requires floating point operands");
        return new llvm::FCmpInst(predicate, left, right);
      }
      if (!left->getType()->isIntOrIntVectorTy() && !left->getType()->isPtrOrPtrVectorTy())
        fail(at, "icmp requires integer operands");
      return new llvm::ICmpInst(predicate, left, right);
    }

    llvm::Instruction* readCast(unsigned operation)
    {
      const char* at = nullptr;
      llvm::Value* operand = readTypeAndValue(&at);
      needWord("to", "expected 'to' after cast value");
      llvm::Type* destination = readType();
      if (!llvm::CastInst::castIsValid(llvm::Instruction::CastOps(operation), operand, destination))
        fail(at, "invalid cast opcode for cast from a type to another");
      return llvm::CastInst::Create(llvm::Instruction::CastOps(operation), operand, destination);
    }

    // zext, uitofp: `nneg`.
    llvm::Instruction* readNonNegativeCast(unsigned operation)
    {
      bool nonNegative = eatWord("nneg");
      llvm::Instruction* instruction = readCast(operation);
      if (nonNegative)
        instruction->setNonNeg();
      return instruction;
    }

    llvm::Instruction* readSelect(const char* keywordAt)
    {
      llvm::FastMathFlags flags = readFastMathFlags();
      const char* at = nullptr;
      llvm::Value* condition = readTypeAndValue(&at);
      need(',', "expected ',' after select condition");
      llvm::Value* ifTrue = readTypeAndValue();
      need(',', "expected ',' after select value");
      llvm::Value* ifFalse = readTypeAndValue();
      if (const char* reason = llvm::SelectInst::areInvalidOperands(condition, ifTrue, ifFalse))
        fail(at, reason);
      llvm::Instruction* instruction = llvm::SelectInst::Create(condition, ifTrue, ifFalse);
      if (flags.any())
      {
        if (!llvm::isa<llvm::FPMathOperator>(instruction))
        {
          instruction->deleteValue();
          fail(keywordAt, "fast-math-flags specified for select without floating-point scalar or vector return type");
        }
        instruction->setFastMathFlags(flags);
      }
      return instruction;
    }

    llvm::Instruction* readExtractElement()
    {
      const char* at = nullptr;
      llvm::Value* vector = readTypeAndValue(&at);
      need(',', "expected ',' after extract value");
      llvm::Value* index = readTypeAndValue();
      if (!llvm::ExtractElementInst::isValidOperands(vector, index))
        fail(at, "invalid extractelement operands");
      return llvm::ExtractElementInst::Create(vector, index);
    }

    llvm::Instruction* readInsertElement()
    {
      const char* at = nullptr;
      llvm::Value* vector = readTypeAndValue(&at);
      need(',', "expected ',' after insertelement value");
      llvm::Value* element = readTypeAndValue();
      need(',', "expected ',' after insertelement value");
      llvm::Value* index = readTypeAndValue();
      if (!llvm::InsertElementInst::isValidOperands(vector, element, index))
        fail(at, "invalid insertelement operands");
      return llvm::InsertElementInst::Create(vector, element, index);
    }

    llvm::Instruction* readShuffleVector()
    {
      const char* at = nullptr;
      llvm::Value* first = readTypeAndValue(&at);
      need(',', "expected ',' after shuffle mask");
      llvm::Value* second = readTypeAndValue();
      need(',', "expected ',' after shuffle value");
      llvm::Value* mask = readTypeAndValue();
      if (!llvm::ShuffleVectorInst::isValidOperands(first, second, mask))
        fail(at, "invalid shufflevector operands");
      return new llvm::ShuffleVectorInst(first, second, mask);
    }

    llvm::Instruction* readPhi(const char* keywordAt, Ending& ending)
    {
      llvm::FastMathFlags flags = readFastMathFlags();
      skip();
      const char* typeAt = p;
      llvm::Type* type = readType();
      if (!type->isFirstClassType())
        fail(typeAt, "phi node must have first class type");
      llvm::SmallVector<std::pair<llvm::Value*, llvm::BasicBlock*>, 16> incoming;
      bool first = true;
      for (;;)
      {
        if (first)
        {
          if (peek() != '[')
            break;
          first = false;
        }
        else if (!eat(','))
          break;
        skip();
        if (*p == '!' && isMetadataNameStart(p[1]))
        {
          ending = Ending::ExtraComma;
          break;
        }
        need('[', "expected '[' in phi value list");
        llvm::Value* value = readValue(type, true);
        need(',', "expected ',' after insertelement value");
        llvm::Value* block = readValue(llvm::Type::getLabelTy(context), true);
        need(']', "expected ']' in phi value list");
        incoming.push_back({value, llvm::cast<llvm::BasicBlock>(block)});
      }
      llvm::PHINode* phi = llvm::PHINode::Create(type, unsigned(incoming.size()));
      for (auto& [value, block] : incoming)
        phi->addIncoming(value, block);
      if (flags.any())
      {
        if (!llvm::isa<llvm::FPMathOperator>(phi))
        {
          phi->deleteValue();
          fail(keywordAt, "fast-math-flags specified for phi without floating-point scalar or vector return type");
        }
        phi->setFastMathFlags(flags);
      }
      return phi;
    }

    llvm::Instruction* readLandingPad()
    {
      llvm::Type* type = readType();
      std::unique_ptr<llvm::LandingPadInst> pad(llvm::LandingPadInst::Create(type, 0));
      pad->setCleanup(eatWord("cleanup"));
      for (;;)
      {
        bool isCatch = false;
        if (eatWord("catch"))
          isCatch = true;
        else if (!eatWord("filter"))
          break;
        const char* at = nullptr;
        llvm::Value* value = readTypeAndValue(&at);
        if (isCatch == llvm::isa<llvm::ArrayType>(value->getType()))
          notRead(at, isCatch ? "a 'catch' clause of an array" : "a 'filter' clause of no array");
        auto* constant = llvm::dyn_cast<llvm::Constant>(value);
        if (!constant)
          fail(at, "clause argument must be a constant");
        pad->addClause(constant);
      }
      return pad.release();
    }

    llvm::Instruction* readAlloca(Ending& ending)
    {
      bool inAlloca = eatWord("inalloca");
      bool swiftError = eatWord("swifterror");
      skip();
      const char* typeAt = p;
      llvm::Type* type = readType();
      if (type->isFunctionTy() || !llvm::PointerType::isValidElementType(type))
        fail(typeAt, "invalid type for alloca");
      llvm::Value* size = nullptr;
      const char* sizeAt = nullptr;
      llvm::MaybeAlign alignment;
      unsigned addressSpace = 0;
      // After `align N`: `, addrspace(N)` (parseOptionalCommaAddrSpace).
      auto readCommaAddressSpace = [&]
      {
        while (eat(','))
        {
          skip();
          if (*p == '!' && isMetadataNameStart(p[1]))
          {
            ending = Ending::ExtraComma;
            return;
          }
          if (peekWord() != "addrspace")
            fail(p, "expected metadata or 'addrspace'");
          addressSpace = readOptionalAddressSpace(0);
        }
      };
      if (eat(','))
      {
        skip();
        std::string_view word = peekWord();
        if (word == "align")
        {
          alignment = readAlignment(false);
          readCommaAddressSpace();
        }
        else if (word == "addrspace")
          addressSpace = readOptionalAddressSpace(0);
        else if (*p == '!' && isMetadataNameStart(p[1]))
          ending = Ending::ExtraComma;
        else
        {
          size = readTypeAndValue(&sizeAt);
          if (eat(','))
          {
            skip();
            word = peekWord();
            if (word == "align")
            {
              alignment = readAlignment(false);
              readCommaAddressSpace();
            }
            else if (word == "addrspace")
              addressSpace = readOptionalAddressSpace(0);
            else if (*p == '!' && isMetadataNameStart(p[1]))
              ending = Ending::ExtraComma;
          }
        }
      }
      if (size && !size->getType()->isIntegerTy())
        fail(sizeAt, "element count must have integer type");
      llvm::SmallPtrSet<llvm::Type*, 4> visited;
      if (!alignment && !type->isSized(&visited))
        fail(typeAt, "Cannot allocate unsized type");
      if (!alignment)
        alignment = module.getDataLayout().getPrefTypeAlign(type);
      auto* instruction = new llvm::AllocaInst(type, addressSpace, size, *alignment);
      instruction->setUsedWithInAlloca(inAlloca);
      instruction->setSwiftError(swiftError);
      return instruction;
    }

    llvm::Instruction* readLoad(Ending& ending)
    {
      bool isAtomic = eatWord("atomic");
      bool isVolatile = eatWord("volatile");
      skip();
      const char* typeAt = p;
      llvm::Type* type = readType();
      need(',', "expected comma after load's type");
      const char* at = nullptr;
      llvm::Value* pointer = readTypeAndValue(&at);
      llvm::SyncScope::ID scope = llvm::SyncScope::System;
      llvm::AtomicOrdering ordering = llvm::AtomicOrdering::NotAtomic;
      readScopeAndOrdering(isAtomic, scope, ordering);
      llvm::MaybeAlign alignment = readOptionalCommaAlign(ending);
      if (!pointer->getType()->isPointerTy() || !type->isFirstClassType())
        fail(at, "load operand must be a pointer to a first class type");
      if (isAtomic && !alignment)
        fail(at, "atomic load must have explicit non-zero alignment");
      if (ordering == llvm::AtomicOrdering::Release || ordering == llvm::AtomicOrdering::AcquireRelease)
        fail(at, "atomic load cannot use Release ordering");
      llvm::SmallPtrSet<llvm::Type*, 4> visited;
      if (!alignment && !type->isSized(&visited))
        fail(typeAt, "loading unsized types is not allowed");
      if (!alignment)
        alignment = module.getDataLayout().getABITypeAlign(type);
      return new llvm::LoadInst(type, pointer, "", isVolatile, *alignment, ordering, scope);
    }

    llvm::Instruction* readStore(Ending& ending)
    {
      bool isAtomic = eatWord("atomic");
      bool isVolatile = eatWord("volatile");
      const char* at = nullptr;
      llvm::Value* value = readTypeAndValue(&at);
      need(',', "expected ',' after store operand");
      const char* pointerAt = nullptr;
      llvm::Value* pointer = readTypeAndValue(&pointerAt);
      llvm::SyncScope::ID scope = llvm::SyncScope::System;
      llvm::AtomicOrdering ordering = llvm::AtomicOrdering::NotAtomic;
      readScopeAndOrdering(isAtomic, scope, ordering);
      llvm::MaybeAlign alignment = readOptionalCommaAlign(ending);
      if (!pointer->getType()->isPointerTy())
        fail(pointerAt, "store operand must be a pointer");
      if (!value->getType()->isFirstClassType())
        fail(at, "store operand must be a first class value");
      if (isAtomic && !alignment)
        fail(at, "atomic store must have explicit non-zero alignment");
      if (ordering == llvm::AtomicOrdering::Acquire || ordering == llvm::AtomicOrdering::AcquireRelease)
        fail(at, "atomic store cannot use Acquire ordering");
      llvm::SmallPtrSet<llvm::Type*, 4> visited;
      if (!alignment && !value->getType()->isSized(&visited))
        fail(at, "storing unsized types is not allowed");
      if (!alignment)
        alignment = module.getDataLayout().getABITypeAlign(value->getType());
      return new llvm::StoreInst(value, pointer, isVolatile, *alignment, ordering, scope);
    }

    llvm::Instruction* readCmpXchg(Ending& ending)
    {
      bool isWeak = eatWord("weak");
      bool isVolatile = eatWord("volatile");
      const char* pointerAt = nullptr;
      llvm::Value* pointer = readTypeAndValue(&pointerAt);
      need(',', "expected ',' after cmpxchg address");
      llvm::Value* compare = readTypeAndValue();
      need(',', "expected ',' after cmpxchg cmp operand");
      const char* newAt = nullptr;
      llvm::Value* replacement = readTypeAndValue(&newAt);
      llvm::SyncScope::ID scope = llvm::SyncScope::System;
      llvm::AtomicOrdering success = llvm::AtomicOrdering::NotAtomic;
      readScopeAndOrdering(true, scope, success);
      llvm::AtomicOrdering failure = readOrdering();
      llvm::MaybeAlign alignment = readOptionalCommaAlign(ending);
      if (!llvm::AtomicCmpXchgInst::isValidSuccessOrdering(success))
        fail(p, "invalid cmpxchg success ordering");
      if (!llvm::AtomicCmpXchgInst::isValidFailureOrdering(failure))
        fail(p, "invalid cmpxchg failure ordering");
      if (!pointer->getType()->isPointerTy())
        fail(pointerAt, "cmpxchg operand must be a pointer");
      if (compare->getType() != replacement->getType())
        fail(newAt, "compare value and new value type do not match");
      if (!replacement->getType()->isFirstClassType())
        fail(newAt, "cmpxchg operand must be a first class value");
      const llvm::Align defaultAlignment(module.getDataLayout().getTypeStoreSize(compare->getType()));
      auto* instruction =
        new llvm::AtomicCmpXchgInst(pointer, compare, replacement, alignment.value_or(defaultAlignment), success, failure, scope);
      instruction->setVolatile(isVolatile);
      instruction->setWeak(isWeak);
      return instruction;
    }

    llvm::Instruction* readAtomicRMW(Ending& ending)
    {
      bool isVolatile = eatWord("volatile");
      std::string_view word = takeWord();
      static const struct
      {
        const char* word;
        llvm::AtomicRMWInst::BinOp operation;
        bool isFloat;
      } operations[] = {
        {"xchg", llvm::AtomicRMWInst::Xchg, false},
        {"add", llvm::AtomicRMWInst::Add, false},
        {"sub", llvm::AtomicRMWInst::Sub, false},
        {"and", llvm::AtomicRMWInst::And, false},
        {"nand", llvm::AtomicRMWInst::Nand, false},
        {"or", llvm::AtomicRMWInst::Or, false},
        {"xor", llvm::AtomicRMWInst::Xor, false},
        {"max", llvm::AtomicRMWInst::Max, false},
        {"min", llvm::AtomicRMWInst::Min, false},
        {"umax", llvm::AtomicRMWInst::UMax, false},
        {"umin", llvm::AtomicRMWInst::UMin, false},
        {"uinc_wrap", llvm::AtomicRMWInst::UIncWrap, false},
        {"udec_wrap", llvm::AtomicRMWInst::UDecWrap, false},
        {"fadd", llvm::AtomicRMWInst::FAdd, true},
        {"fsub", llvm::AtomicRMWInst::FSub, true},
        {"fmax", llvm::AtomicRMWInst::FMax, true},
        {"fmin", llvm::AtomicRMWInst::FMin, true},
      };
      const auto* found =
        std::find_if(std::begin(operations), std::end(operations), [&](const auto& o) { return word == o.word; });
      if (found == std::end(operations))
        fail(p, "expected binary operation in atomicrmw");
      const char* pointerAt = nullptr;
      llvm::Value* pointer = readTypeAndValue(&pointerAt);
      need(',', "expected ',' after atomicrmw address");
      const char* valueAt = nullptr;
      llvm::Value* value = readTypeAndValue(&valueAt);
      llvm::SyncScope::ID scope = llvm::SyncScope::System;
      llvm::AtomicOrdering ordering = llvm::AtomicOrdering::NotAtomic;
      readScopeAndOrdering(true, scope, ordering);
      llvm::MaybeAlign alignment = readOptionalCommaAlign(ending);
      if (ordering == llvm::AtomicOrdering::Unordered)
        fail(p, "atomicrmw cannot be unordered");
      if (!pointer->getType()->isPointerTy())
        fail(pointerAt, "atomicrmw operand must be a pointer");
      llvm::Type* type = value->getType();
      if (type->isScalableTy())
        fail(valueAt, "atomicrmw operand may not be scalable");
      if (found->operation == llvm::AtomicRMWInst::Xchg)
      {
        if (!type->isIntegerTy() && !type->isFloatingPointTy() && !type->isPointerTy())
          fail(valueAt, "atomicrmw xchg operand must be an integer, floating point, or pointer type");
      }
      else if (found->isFloat ? !type->isFPOrFPVectorTy() : !type->isIntegerTy())
        fail(valueAt, "atomicrmw operand of the wrong type");
      uint64_t bits = module.getDataLayout().getTypeStoreSizeInBits(type);
      if (bits < 8 || (bits & (bits - 1)))
        fail(valueAt, "atomicrmw operand must be power-of-two byte-sized integer");
      const llvm::Align defaultAlignment(module.getDataLayout().getTypeStoreSize(type));
      auto* instruction =
        new llvm::AtomicRMWInst(found->operation, pointer, value, alignment.value_or(defaultAlignment), ordering, scope);
      instruction->setVolatile(isVolatile);
      return instruction;
    }

    llvm::Instruction* readFence()
    {
      llvm::SyncScope::ID scope = llvm::SyncScope::System;
      llvm::AtomicOrdering ordering = llvm::AtomicOrdering::NotAtomic;
      readScopeAndOrdering(true, scope, ordering);
      if (ordering == llvm::AtomicOrdering::Unordered)
        fail(p, "fence cannot be unordered");
      if (ordering == llvm::AtomicOrdering::Monotonic)
        fail(p, "fence cannot be monotonic");
      return new llvm::FenceInst(context, ordering, scope);
    }

    llvm::Instruction* readGetElementPtr(Ending& ending)
    {
      llvm::GEPNoWrapFlags flags = llvm::GEPNoWrapFlags::none();
      for (;;)
        if (eatWord("inbounds"))
          flags |= llvm::GEPNoWrapFlags::inBounds();
        else if (eatWord("nusw"))
          flags |= llvm::GEPNoWrapFlags::noUnsignedSignedWrap();
        else if (eatWord("nuw"))
          flags |= llvm::GEPNoWrapFlags::noUnsignedWrap();
        else
          break;
      llvm::Type* type = readType();
      need(',', "expected comma after getelementptr's type");
      const char* at = nullptr;
      llvm::Value* pointer = readTypeAndValue(&at);
      llvm::Type* baseType = pointer->getType();
      if (!llvm::isa<llvm::PointerType>(baseType->getScalarType()))
        fail(at, "base of getelementptr must be a pointer");
      llvm::SmallVector<llvm::Value*, 16> indices;
      llvm::ElementCount width =
        baseType->isVectorTy() ? llvm::cast<llvm::VectorType>(baseType)->getElementCount() : llvm::ElementCount::getFixed(0);
      while (eat(','))
      {
        skip();
        if (*p == '!' && isMetadataNameStart(p[1]))
        {
          ending = Ending::ExtraComma;
          break;
        }
        const char* indexAt = nullptr;
        llvm::Value* index = readTypeAndValue(&indexAt);
        if (!index->getType()->isIntOrIntVectorTy())
          fail(indexAt, "getelementptr index must be an integer");
        if (auto* vectorType = llvm::dyn_cast<llvm::VectorType>(index->getType()))
        {
          llvm::ElementCount count = vectorType->getElementCount();
          if (width != llvm::ElementCount::getFixed(0) && width != count)
            fail(indexAt, "getelementptr vector index has a wrong number of elements");
          width = count;
        }
        indices.push_back(index);
      }
      llvm::SmallPtrSet<llvm::Type*, 4> visited;
      if (!indices.empty() && !type->isSized(&visited))
        fail(at, "base element of getelementptr must be sized");
      auto* structType = llvm::dyn_cast<llvm::StructType>(type);
      if (structType && structType->containsScalableVectorType())
        fail(at, "getelementptr cannot target structure that contains scalable vector type");
      if (!llvm::GetElementPtrInst::getIndexedType(type, indices))
        fail(at, "invalid getelementptr indices");
      llvm::GetElementPtrInst* instruction = llvm::GetElementPtrInst::Create(type, pointer, indices);
      instruction->setNoWrapFlags(flags);
      return instruction;
    }

    llvm::Instruction* readExtractValue(Ending& ending)
    {
      const char* at = nullptr;
      llvm::Value* aggregate = readTypeAndValue(&at);
      llvm::SmallVector<unsigned, 4> indices;
      readIndexList(indices, ending);
      if (!aggregate->getType()->isAggregateType())
        fail(at, "extractvalue operand must be aggregate type");
      if (!llvm::ExtractValueInst::getIndexedType(aggregate->getType(), indices))
        fail(at, "invalid indices for extractvalue");
      return llvm::ExtractValueInst::Create(aggregate, indices);
    }

    llvm::Instruction* readInsertValue(Ending& ending)
    {
      const char* at = nullptr;
      llvm::Value* aggregate = readTypeAndValue(&at);
      need(',', "expected comma after insertvalue operand");
      const char* valueAt = nullptr;
      llvm::Value* value = readTypeAndValue(&valueAt);
      llvm::SmallVector<unsigned, 4> indices;
      readIndexList(indices, ending);
      if (!aggregate->getType()->isAggregateType())
        fail(at, "insertvalue operand must be aggregate type");
      llvm::Type* indexedType = llvm::ExtractValueInst::getIndexedType(aggregate->getType(), indices);
      if (!indexedType)
        fail(at, "invalid indices for insertvalue");
      if (indexedType != value->getType())
        fail(valueAt, "insertvalue operand and field disagree in type");
      return llvm::InsertValueInst::Create(aggregate, value, indices);
    }

    // Metadata (LLParser's parseMetadata, parseMDNode, parseMDNodeID, parseMDTuple, parseStandaloneMetadata,
    // parseNamedMetadata, parseMetadataAttachment, parseDebugRecord). A numbered node is made where the text defines it,
    // as LLParser makes it: a reference before its definition is a temporary node, which the node replaces when it is
    // made. kpp writes a function's metadata before the function, so most references find their node made.

    // The name of `!name` (LLLexer's MetadataVar, unescaped), at its '!'.
    std::string_view readMetadataName()
    {
      const char* from = ++p;
      while (isMetadataNameChar(*p))
        p++;
      return unescape(std::string_view(from, size_t(p - from)));
    }

    // A metadata id (parseUInt32), at p.
    uint32_t readMetadataID()
    {
      skip();
      const char* at = p;
      uint32_t id = readUInt32();
      if (id >= MAX_METADATA_ID)
        notRead(at, "a metadata id of " + std::to_string(id) + " (kpp numbers a module's metadata from 0)");
      return id;
    }

    // The node numbered `id`, or null where there is none (yet).
    llvm::MDNode* numberedNode(uint32_t id) { return id < numberedMetadata.size() ? numberedMetadata[id].node.get() : nullptr; }

    // The entry of numbered metadata `id` (LLParser's NumberedMetadata[id]).
    llvm::TrackingMDNodeRef& metadataSlot(uint32_t id)
    {
      if (id >= numberedMetadata.size())
        numberedMetadata.resize(std::max<size_t>(size_t(id) + 1, numberedMetadata.size() * 2));
      return numberedMetadata[id].node;
    }

    // `N` after a '!' (parseMDNodeID): the node numbered N, or a forward reference's temporary.
    llvm::MDNode* readMDNodeID()
    {
      skip();
      const char* at = p;
      uint32_t id = readMetadataID();
      if (llvm::MDNode* node = numberedNode(id))
        return node;
      llvm::TrackingMDNodeRef& slot = metadataSlot(id);
      ForwardMetadata& forward = forwardMetadata[id];
      forward.node = llvm::MDTuple::getTemporary(context, std::nullopt);
      forward.at = at;
      llvm::MDNode* node = forward.node.get();
      slot.reset(node);
      return node;
    }

    // `{...}` after a tuple's '!' (parseMDTuple, parseMDNodeVector).
    llvm::MDNode* readMDTuple(bool isDistinct)
    {
      need('{', "expected '{' here");
      llvm::SmallVector<llvm::Metadata*, 16> elements;
      if (!eat('}'))
      {
        do
        {
          if (eatWord("null"))
            elements.push_back(nullptr);
          else
            elements.push_back(readMetadata(false));
        } while (eat(','));
        need('}', "expected end of metadata node");
      }
      return isDistinct ? llvm::MDTuple::getDistinct(context, elements) : llvm::MDTuple::get(context, elements);
    }

    // `N` or `{...}` after a '!' (parseMDNodeTail).
    llvm::MDNode* readMDNodeTail()
    {
      if (peek() == '{')
        return readMDTuple(false);
      return readMDNodeID();
    }

    // A node (parseMDNode): a specialized node, `!N` or `!{...}`.
    llvm::MDNode* readMDNode()
    {
      skip();
      if (*p == '!' && isMetadataNameStart(p[1]))
      {
        const char* at = p;
        std::string_view name = readMetadataName();
        return readSpecializedNode(name, at, false);
      }
      need('!', "expected '!' here");
      return readMDNodeTail();
    }

    // Metadata (parseMetadata): a specialized node, `!N`, `!{...}`, `!"string"`, or a typed value as metadata; a
    // function's local values only where `local` says so (a debug record's operand, a call's metadata argument).
    llvm::Metadata* readMetadata(bool local)
    {
      skip();
      if (*p == '!' && isMetadataNameStart(p[1]))
      {
        const char* at = p;
        std::string_view name = readMetadataName();
        if (name == "DIArgList")
          notRead(at, "a !DIArgList");
        return readSpecializedNode(name, at, false);
      }
      if (*p != '!')
        return readValueAsMetadata(local);
      p++;
      if (peek() == '"')
        return llvm::MDString::get(context, ref(readString()));
      return readMDNodeTail();
    }

    // `type value` as metadata (parseValueAsMetadata).
    llvm::Metadata* readValueAsMetadata(bool local)
    {
      skip();
      const char* at = p;
      llvm::Type* type = readType(false, "expected metadata operand");
      if (type->isMetadataTy())
        fail(at, "invalid metadata-value-metadata roundtrip");
      return llvm::ValueAsMetadata::get(readValue(type, local));
    }

    // `!kind !N` (parseMetadataAttachment), at the '!'.
    llvm::MDNode* readAttachment(unsigned& kind)
    {
      std::string_view name = readMetadataName();
      kind = name == "dbg" ? unsigned(llvm::LLVMContext::MD_dbg) : module.getMDKindID(ref(name));
      return readMDNode();
    }

    // A global variable's or a function's attachment (parseGlobalObjectMetadataAttachment), at its '!'.
    void readGlobalObjectAttachment(llvm::GlobalObject& object)
    {
      unsigned kind = 0;
      llvm::MDNode* node = readAttachment(kind);
      object.addMetadata(kind, *node);
    }

    // `!N = ...` (parseStandaloneMetadata), at the '!'.
    void readStandaloneMetadata()
    {
      p++;
      skip();
      const char* at = p;
      uint32_t id = readMetadataID();
      need('=', "expected '=' here");
      bool isDistinct = eatWord("distinct");
      skip();
      llvm::MDNode* node = nullptr;
      if (*p == '!' && isMetadataNameStart(p[1]))
      {
        const char* nameAt = p;
        std::string_view name = readMetadataName();
        node = readSpecializedNode(name, nameAt, isDistinct);
      }
      else
      {
        need('!', "Expected '!' here");
        node = readMDTuple(isDistinct);
      }
      auto forward = forwardMetadata.find(id);
      if (forward != forwardMetadata.end())
      {
        forward->second.node->replaceAllUsesWith(node);
        forwardMetadata.erase(forward);
        return;
      }
      if (numberedNode(id))
        fail(at, "Metadata id is already used");
      metadataSlot(id).reset(node);
    }

    // `!name = !{!N, ...}` (parseNamedMetadata), at the '!'.
    void readNamedMetadata()
    {
      std::string_view name = readMetadataName();
      need('=', "expected '=' here");
      need('!', "Expected '!' here");
      need('{', "Expected '{' here");
      llvm::NamedMDNode* named = module.getOrInsertNamedMetadata(ref(name));
      if (peek() != '}')
        do
        {
          skip();
          const char* at = p;
          llvm::MDNode* node = nullptr;
          if (*p == '!' && isMetadataNameStart(p[1]))
          {
            std::string_view kind = readMetadataName();
            if (kind == "DIArgList")
              fail(at, "found DIArgList outside of function");
            if (kind != "DIExpression")
              fail(at, "Expected '!' here");
            node = readDIExpressionBody(false);
          }
          else
          {
            need('!', "Expected '!' here");
            node = readMDNodeID();
          }
          named->addOperand(node);
        } while (eat(','));
      need('}', "expected end of metadata node");
    }

    // A debug record after its '#' (parseDebugRecord): made, and not yet in its block.
    llvm::DbgRecord* readDebugRecord()
    {
      skip();
      const char* at = p;
      std::string_view word = takeWord();
      using LocationType = llvm::DbgVariableRecord::LocationType;
      LocationType type = LocationType::Value;
      if (word == "dbg_declare")
        type = LocationType::Declare;
      else if (word == "dbg_value")
        type = LocationType::Value;
      else if (word == "dbg_label")
      {
        need('(', "Expected '(' here");
        llvm::MDNode* label = readMDNode();
        need(',', "Expected ',' here");
        llvm::MDNode* location = readMDNode();
        need(')', "Expected ')' here");
        return llvm::DbgLabelRecord::createUnresolvedDbgLabelRecord(label, location);
      }
      else if (word == "dbg_assign")
        notRead(at, "a #dbg_assign record");
      else
        fail(at, "expected debug record type here");
      need('(', "Expected '(' here");
      llvm::Metadata* value = readMetadata(true);
      need(',', "Expected ',' here");
      llvm::MDNode* variable = readMDNode();
      need(',', "Expected ',' here");
      llvm::MDNode* expression = readMDNode();
      need(',', "Expected ',' here");
      llvm::MDNode* location = readMDNode();
      need(')', "Expected ')' here");
      return llvm::DbgVariableRecord::createUnresolvedDbgVariableRecord(type, value, variable, expression, nullptr, nullptr,
                                                                        nullptr, location);
    }

    // Specialized nodes (LLParser's parseSpecializedMDNode and the parser of each kind: the same fields, the same
    // defaults and limits, the same call that makes the node).

    // A field of a specialized node (LLParser's MDFieldImpl and its kinds): its value, its default until the text gives
    // one, and whether the text gave one.
    struct UnsignedField
    {
      uint64_t value = 0;
      uint64_t max = UINT64_MAX;
      bool seen = false;
    };

    struct SignedField
    {
      int64_t value = 0;
      int64_t min = INT64_MIN;
      int64_t max = INT64_MAX;
      bool seen = false;
    };

    struct BoolField
    {
      bool value = false;
      bool seen = false;
    };

    struct MetadataField
    {
      llvm::Metadata* value = nullptr;
      bool allowNull = true;
      bool seen = false;
    };

    struct StringField
    {
      llvm::MDString* value = nullptr;
      bool allowEmpty = true;
      bool seen = false;
    };

    struct FlagsField
    {
      llvm::DINode::DIFlags value = llvm::DINode::FlagZero;
      bool seen = false;
    };

    struct SubprogramFlagsField
    {
      llvm::DISubprogram::DISPFlags value = llvm::DISubprogram::SPFlagZero;
      bool seen = false;
    };

    struct IntegerField
    {
      llvm::APSInt value;
      bool seen = false;
    };

    struct ChecksumKindField
    {
      llvm::DIFile::ChecksumKind value = llvm::DIFile::CSK_MD5;
      bool seen = false;
    };

    // A number or metadata (MDSignedOrMDField).
    struct SignedOrMetadataField
    {
      enum class Is
      {
        Neither,
        Number,
        Metadata,
      };

      SignedField number;
      MetadataField metadata;
      Is is = Is::Neither;
      bool seen = false;
    };

    void seeField(std::string_view label, bool& seen)
    {
      if (seen)
        fail(p, "field '" + std::string(label) + "' cannot be specified more than once");
      seen = true;
    }

    // A node's fields, `(label: value, ...)`, after the node's name (parseMDFieldsImpl): `readField` reads the value of
    // the field of the label it is given, and is false for a label the node does not have. Returns where the ')' is,
    // where a missing field is reported.
    template<typename ReadField>
    const char* readFields(ReadField readField)
    {
      need('(', "expected '(' here");
      if (peek() != ')')
        do
        {
          skip();
          const char* labelAt = p;
          if (*p == '"')
            notRead(p, "a quoted field label");
          const char* q = p;
          while (isNameChar(*q))
            q++;
          if (q == p || *q != ':')
            fail(labelAt, "expected field label here");
          std::string_view label(p, size_t(q - p));
          p = q + 1;
          if (!readField(label))
            fail(labelAt, "invalid field '" + std::string(label) + "'");
        } while (eat(','));
      skip();
      const char* closing = p;
      need(')', "expected ')' here");
      return closing;
    }

    void require(const char* closing, bool seen, const char* label)
    {
      if (!seen)
        fail(closing, std::string("missing required field '") + label + "'");
    }

    // An unsigned number of at most `max` (MDUnsignedField).
    uint64_t readUnsigned(std::string_view label, uint64_t max)
    {
      skip();
      Integer integer = readInteger("expected unsigned integer");
      if (integer.negative)
        fail(integer.at, "expected unsigned integer");
      if (integer.small ? integer.magnitude > max : integer.apsInt().ugt(max))
        fail(integer.at, "value for '" + std::string(label) + "' too large, limit is " + std::to_string(max));
      return integer.small ? integer.magnitude : integer.apsInt().getZExtValue();
    }

    // A signed number from `min` to `max` (MDSignedField).
    int64_t readSigned(std::string_view label, int64_t min, int64_t max)
    {
      skip();
      Integer integer = readInteger("expected signed integer");
      bool tooSmall = false;
      bool tooLarge = false;
      int64_t value = 0;
      if (integer.small)
      {
        value = integer.negative ? -int64_t(integer.magnitude) : int64_t(integer.magnitude);
        tooSmall = value < min;
        tooLarge = value > max;
      }
      else
      {
        llvm::APSInt big = integer.apsInt();
        tooSmall = big < min;
        tooLarge = big > max;
        if (!tooSmall && !tooLarge)
          value = big.getExtValue();
      }
      if (tooSmall)
        fail(integer.at, "value for '" + std::string(label) + "' too small, limit is " + std::to_string(min));
      if (tooLarge)
        fail(integer.at, "value for '" + std::string(label) + "' too large, limit is " + std::to_string(max));
      return value;
    }

    void readField(std::string_view label, UnsignedField& field)
    {
      seeField(label, field.seen);
      field.value = readUnsigned(label, field.max);
    }

    void readField(std::string_view label, SignedField& field)
    {
      seeField(label, field.seen);
      field.value = readSigned(label, field.min, field.max);
    }

    void readField(std::string_view label, BoolField& field)
    {
      seeField(label, field.seen);
      std::string_view word = peekWord();
      if (word != "true" && word != "false")
        fail(p, "expected 'true' or 'false'");
      field.value = word == "true";
      p += word.size();
    }

    void readField(std::string_view label, MetadataField& field)
    {
      seeField(label, field.seen);
      skip();
      const char* at = p;
      if (eatWord("null"))
      {
        if (!field.allowNull)
          fail(at, "'" + std::string(label) + "' cannot be null");
        field.value = nullptr;
        return;
      }
      field.value = readMetadata(false);
    }

    void readField(std::string_view label, StringField& field)
    {
      seeField(label, field.seen);
      skip();
      const char* at = p;
      std::string_view text = readString();
      if (!field.allowEmpty && text.empty())
        fail(at, "'" + std::string(label) + "' cannot be empty");
      field.value = text.empty() ? nullptr : llvm::MDString::get(context, ref(text));
    }

    // `flag | flag | N` (DIFlagField).
    void readField(std::string_view label, FlagsField& field)
    {
      seeField(label, field.seen);
      llvm::DINode::DIFlags combined = llvm::DINode::FlagZero;
      do
      {
        skip();
        if (isDigit(*p))
        {
          combined |= llvm::DINode::DIFlags(readUInt32());
          continue;
        }
        const char* at = p;
        std::string_view word = takeWord();
        if (word.compare(0, 6, "DIFlag") != 0)
          fail(at, "expected debug info flag");
        llvm::DINode::DIFlags flag = llvm::DINode::getFlag(ref(word));
        if (!flag)
          fail(at, "invalid debug info flag '" + std::string(word) + "'");
        combined |= flag;
      } while (eat('|'));
      field.value = combined;
    }

    // `flag | flag | N` (DISPFlagField).
    void readField(std::string_view label, SubprogramFlagsField& field)
    {
      seeField(label, field.seen);
      llvm::DISubprogram::DISPFlags combined = llvm::DISubprogram::SPFlagZero;
      do
      {
        skip();
        if (isDigit(*p))
        {
          combined |= llvm::DISubprogram::DISPFlags(readUInt32());
          continue;
        }
        const char* at = p;
        std::string_view word = takeWord();
        if (word.compare(0, 8, "DISPFlag") != 0)
          fail(at, "expected debug info flag");
        llvm::DISubprogram::DISPFlags flag = llvm::DISubprogram::getFlag(ref(word));
        if (!flag)
          fail(at, "invalid subprogram debug info flag '" + std::string(word) + "'");
        combined |= flag;
      } while (eat('|'));
      field.value = combined;
    }

    // An integer as LLLexer reads it (MDAPSIntField).
    void readField(std::string_view label, IntegerField& field)
    {
      seeField(label, field.seen);
      field.value = readInteger("expected integer").apsInt();
    }

    void readField(std::string_view label, ChecksumKindField& field)
    {
      seeField(label, field.seen);
      skip();
      const char* at = p;
      std::string_view word = takeWord();
      std::optional<llvm::DIFile::ChecksumKind> kind = llvm::DIFile::getChecksumKind(ref(word));
      if (word.compare(0, 4, "CSK_") != 0 || !kind)
        fail(at, "invalid checksum kind '" + std::string(word) + "'");
      field.value = *kind;
    }

    void readField(std::string_view label, SignedOrMetadataField& field)
    {
      seeField(label, field.seen);
      skip();
      bool isFloat = false;
      if (atNumber() && (scanNumber(isFloat), !isFloat))
      {
        field.number.value = readSigned(label, field.number.min, field.number.max);
        field.is = SignedOrMetadataField::Is::Number;
        return;
      }
      const char* at = p;
      if (eatWord("null"))
      {
        if (!field.metadata.allowNull)
          fail(at, "'" + std::string(label) + "' cannot be null");
        field.metadata.value = nullptr;
      }
      else
        field.metadata.value = readMetadata(false);
      field.is = SignedOrMetadataField::Is::Metadata;
    }

    // A DWARF constant (DwarfTagField, DwarfAttEncodingField, DwarfLangField, DwarfCCField, DwarfVirtualityField): a
    // number of at most field.max, or a keyword of `prefix`, which `lookup` gives the value of (`invalid` for none).
    template<typename Lookup>
    void readDwarfField(std::string_view label, UnsignedField& field, std::string_view prefix, const char* expected,
                        const char* invalidMessage, Lookup lookup, unsigned invalid)
    {
      seeField(label, field.seen);
      skip();
      if (atNumber())
      {
        field.value = readUnsigned(label, field.max);
        return;
      }
      const char* at = p;
      std::string_view word = takeWord();
      if (word.compare(0, prefix.size(), prefix) != 0)
        fail(at, expected);
      unsigned value = lookup(ref(word));
      if (value == invalid)
        fail(at, std::string(invalidMessage) + " '" + std::string(word) + "'");
      field.value = value;
    }

    void readTagField(std::string_view label, UnsignedField& field)
    {
      readDwarfField(label, field, "DW_TAG_", "expected DWARF tag", "invalid DWARF tag",
                     [](llvm::StringRef word) { return llvm::dwarf::getTag(word); }, unsigned(llvm::dwarf::DW_TAG_invalid));
    }

    void readEncodingField(std::string_view label, UnsignedField& field)
    {
      readDwarfField(label, field, "DW_ATE_", "expected DWARF type attribute encoding", "invalid DWARF type attribute encoding",
                     [](llvm::StringRef word) { return llvm::dwarf::getAttributeEncoding(word); }, 0);
    }

    void readLanguageField(std::string_view label, UnsignedField& field)
    {
      readDwarfField(label, field, "DW_LANG_", "expected DWARF language", "invalid DWARF language",
                     [](llvm::StringRef word) { return llvm::dwarf::getLanguage(word); }, 0);
    }

    void readCallingConventionField(std::string_view label, UnsignedField& field)
    {
      readDwarfField(label, field, "DW_CC_", "expected DWARF calling convention", "invalid DWARF calling convention",
                     [](llvm::StringRef word) { return llvm::dwarf::getCallingConvention(word); }, 0);
    }

    void readVirtualityField(std::string_view label, UnsignedField& field)
    {
      readDwarfField(label, field, "DW_VIRTUALITY_", "expected DWARF virtuality code", "invalid DWARF virtuality code",
                     [](llvm::StringRef word) { return llvm::dwarf::getVirtuality(word); },
                     unsigned(llvm::dwarf::DW_VIRTUALITY_invalid));
    }

    // A compile unit's emission kind (EmissionKindField) or name table kind (NameTableKindField): a number or a keyword.
    void readEmissionKindField(std::string_view label, UnsignedField& field)
    {
      seeField(label, field.seen);
      skip();
      if (atNumber())
      {
        field.value = readUnsigned(label, field.max);
        return;
      }
      const char* at = p;
      std::string_view word = takeWord();
      if (word != "NoDebug" && word != "FullDebug" && word != "LineTablesOnly" && word != "DebugDirectivesOnly")
        fail(at, "expected emission kind");
      std::optional<llvm::DICompileUnit::DebugEmissionKind> kind = llvm::DICompileUnit::getEmissionKind(ref(word));
      if (!kind)
        fail(at, "invalid emission kind '" + std::string(word) + "'");
      field.value = *kind;
    }

    void readNameTableKindField(std::string_view label, UnsignedField& field)
    {
      seeField(label, field.seen);
      skip();
      if (atNumber())
      {
        field.value = readUnsigned(label, field.max);
        return;
      }
      const char* at = p;
      std::string_view word = takeWord();
      if (word != "GNU" && word != "Apple" && word != "None" && word != "Default")
        fail(at, "expected nameTable kind");
      std::optional<llvm::DICompileUnit::DebugNameTableKind> kind = llvm::DICompileUnit::getNameTableKind(ref(word));
      if (!kind)
        fail(at, "invalid nameTable kind '" + std::string(word) + "'");
      field.value = unsigned(*kind);
    }

    // The specialized node of kind `name`, after its name (parseSpecializedMDNode).
    llvm::MDNode* readSpecializedNode(std::string_view name, const char* at, bool isDistinct)
    {
      if (name == "DILocation")
        return readDILocation(isDistinct);
      if (name == "DIExpression")
        return readDIExpressionBody(isDistinct);
      if (name == "DILocalVariable")
        return readDILocalVariable(isDistinct);
      if (name == "DIDerivedType")
        return readDIDerivedType(isDistinct);
      if (name == "DISubprogram")
        return readDISubprogram(at, isDistinct);
      if (name == "DICompositeType")
        return readDICompositeType(isDistinct);
      if (name == "DILexicalBlock")
        return readDILexicalBlock(isDistinct);
      if (name == "DIEnumerator")
        return readDIEnumerator(isDistinct);
      if (name == "DIFile")
        return readDIFile(isDistinct);
      if (name == "DIGlobalVariableExpression")
        return readDIGlobalVariableExpression(isDistinct);
      if (name == "DIGlobalVariable")
        return readDIGlobalVariable(isDistinct);
      if (name == "DISubroutineType")
        return readDISubroutineType(isDistinct);
      if (name == "DISubrange")
        return readDISubrange(isDistinct);
      if (name == "DIBasicType")
        return readDIBasicType(isDistinct);
      if (name == "DICompileUnit")
        return readDICompileUnit(at, isDistinct);
      static const char* const others[] = {
        "DIAssignID", "GenericDINode", "DIGenericSubrange", "DIStringType", "DILexicalBlockFile", "DICommonBlock",
        "DINamespace", "DIMacro", "DIMacroFile", "DIModule", "DITemplateTypeParameter", "DITemplateValueParameter",
        "DILabel", "DIObjCProperty", "DIImportedEntity",
      };
      for (const char* other : others)
        if (name == other)
          notRead(at, "a !" + std::string(name) + " node");
      fail(at, "expected metadata type");
    }

    llvm::MDNode* readDILocation(bool isDistinct)
    {
      UnsignedField line{0, UINT32_MAX};
      UnsignedField column{0, UINT16_MAX};
      MetadataField scope{nullptr, false};
      MetadataField inlinedAt;
      BoolField isImplicitCode{false};
      const char* closing = readFields([&](std::string_view label)
      {
        if (label == "line")
          readField(label, line);
        else if (label == "scope")
          readField(label, scope);
        else if (label == "column")
          readField(label, column);
        else if (label == "inlinedAt")
          readField(label, inlinedAt);
        else if (label == "isImplicitCode")
          readField(label, isImplicitCode);
        else
          return false;
        return true;
      });
      require(closing, scope.seen, "scope");
      if (isDistinct)
        return llvm::DILocation::getDistinct(context, unsigned(line.value), unsigned(column.value), scope.value, inlinedAt.value,
                                             isImplicitCode.value);
      return llvm::DILocation::get(context, unsigned(line.value), unsigned(column.value), scope.value, inlinedAt.value,
                                   isImplicitCode.value);
    }

    // `(...)` of a DIExpression (parseDIExpressionBody).
    llvm::MDNode* readDIExpressionBody(bool isDistinct)
    {
      need('(', "expected '(' here");
      llvm::SmallVector<uint64_t, 8> elements;
      if (peek() != ')')
        do
        {
          skip();
          const char* at = p;
          if (atNumber())
          {
            Integer integer = readInteger("expected unsigned integer");
            if (integer.negative)
              fail(at, "expected unsigned integer");
            if (!integer.small && integer.apsInt().ugt(UINT64_MAX))
              fail(at, "element too large, limit is " + std::to_string(UINT64_MAX));
            elements.push_back(integer.small ? integer.magnitude : integer.apsInt().getZExtValue());
            continue;
          }
          std::string_view word = takeWord();
          if (word.compare(0, 6, "DW_OP_") == 0)
          {
            unsigned operation = llvm::dwarf::getOperationEncoding(ref(word));
            if (!operation)
              fail(at, "invalid DWARF op '" + std::string(word) + "'");
            elements.push_back(operation);
            continue;
          }
          if (word.compare(0, 7, "DW_ATE_") == 0)
          {
            unsigned encoding = llvm::dwarf::getAttributeEncoding(ref(word));
            if (!encoding)
              fail(at, "invalid DWARF attribute encoding '" + std::string(word) + "'");
            elements.push_back(encoding);
            continue;
          }
          fail(at, "expected unsigned integer");
        } while (eat(','));
      need(')', "expected ')' here");
      if (isDistinct)
        return llvm::DIExpression::getDistinct(context, elements);
      return llvm::DIExpression::get(context, elements);
    }

    llvm::MDNode* readDILocalVariable(bool isDistinct)
    {
      MetadataField scope{nullptr, false};
      StringField name;
      UnsignedField arg{0, UINT16_MAX};
      MetadataField file;
      UnsignedField line{0, UINT32_MAX};
      MetadataField type;
      FlagsField flags;
      UnsignedField align{0, UINT32_MAX};
      MetadataField annotations;
      const char* closing = readFields([&](std::string_view label)
      {
        if (label == "name")
          readField(label, name);
        else if (label == "arg")
          readField(label, arg);
        else if (label == "scope")
          readField(label, scope);
        else if (label == "file")
          readField(label, file);
        else if (label == "line")
          readField(label, line);
        else if (label == "type")
          readField(label, type);
        else if (label == "flags")
          readField(label, flags);
        else if (label == "align")
          readField(label, align);
        else if (label == "annotations")
          readField(label, annotations);
        else
          return false;
        return true;
      });
      require(closing, scope.seen, "scope");
      if (isDistinct)
        return llvm::DILocalVariable::getDistinct(context, scope.value, name.value, file.value, unsigned(line.value), type.value,
                                                  unsigned(arg.value), flags.value, uint32_t(align.value), annotations.value);
      return llvm::DILocalVariable::get(context, scope.value, name.value, file.value, unsigned(line.value), type.value,
                                        unsigned(arg.value), flags.value, uint32_t(align.value), annotations.value);
    }

    llvm::MDNode* readDIDerivedType(bool isDistinct)
    {
      UnsignedField tag{0, llvm::dwarf::DW_TAG_hi_user};
      StringField name;
      MetadataField file;
      UnsignedField line{0, UINT32_MAX};
      MetadataField scope;
      MetadataField baseType;
      UnsignedField size{0, UINT64_MAX};
      UnsignedField align{0, UINT32_MAX};
      UnsignedField offset{0, UINT64_MAX};
      FlagsField flags;
      MetadataField extraData;
      UnsignedField dwarfAddressSpace{UINT32_MAX, UINT32_MAX};
      MetadataField annotations;
      UnsignedField ptrAuthKey{0, 7};
      BoolField ptrAuthIsAddressDiscriminated;
      UnsignedField ptrAuthExtraDiscriminator{0, 0xffff};
      BoolField ptrAuthIsaPointer;
      BoolField ptrAuthAuthenticatesNullValues;
      const char* closing = readFields([&](std::string_view label)
      {
        if (label == "tag")
          readTagField(label, tag);
        else if (label == "baseType")
          readField(label, baseType);
        else if (label == "size")
          readField(label, size);
        else if (label == "scope")
          readField(label, scope);
        else if (label == "flags")
          readField(label, flags);
        else if (label == "offset")
          readField(label, offset);
        else if (label == "name")
          readField(label, name);
        else if (label == "extraData")
          readField(label, extraData);
        else if (label == "file")
          readField(label, file);
        else if (label == "line")
          readField(label, line);
        else if (label == "align")
          readField(label, align);
        else if (label == "dwarfAddressSpace")
          readField(label, dwarfAddressSpace);
        else if (label == "annotations")
          readField(label, annotations);
        else if (label == "ptrAuthKey")
          readField(label, ptrAuthKey);
        else if (label == "ptrAuthIsAddressDiscriminated")
          readField(label, ptrAuthIsAddressDiscriminated);
        else if (label == "ptrAuthExtraDiscriminator")
          readField(label, ptrAuthExtraDiscriminator);
        else if (label == "ptrAuthIsaPointer")
          readField(label, ptrAuthIsaPointer);
        else if (label == "ptrAuthAuthenticatesNullValues")
          readField(label, ptrAuthAuthenticatesNullValues);
        else
          return false;
        return true;
      });
      require(closing, tag.seen, "tag");
      require(closing, baseType.seen, "baseType");
      std::optional<unsigned> addressSpace;
      if (dwarfAddressSpace.value != UINT32_MAX)
        addressSpace = unsigned(dwarfAddressSpace.value);
      std::optional<llvm::DIDerivedType::PtrAuthData> ptrAuthData;
      if (ptrAuthKey.value)
        ptrAuthData.emplace(unsigned(ptrAuthKey.value), ptrAuthIsAddressDiscriminated.value,
                            unsigned(ptrAuthExtraDiscriminator.value), ptrAuthIsaPointer.value,
                            ptrAuthAuthenticatesNullValues.value);
      if (isDistinct)
        return llvm::DIDerivedType::getDistinct(context, unsigned(tag.value), name.value, file.value, unsigned(line.value),
                                                scope.value, baseType.value, size.value, uint32_t(align.value), offset.value,
                                                addressSpace, ptrAuthData, flags.value, extraData.value, annotations.value);
      return llvm::DIDerivedType::get(context, unsigned(tag.value), name.value, file.value, unsigned(line.value), scope.value,
                                      baseType.value, size.value, uint32_t(align.value), offset.value, addressSpace, ptrAuthData,
                                      flags.value, extraData.value, annotations.value);
    }

    llvm::MDNode* readDICompositeType(bool isDistinct)
    {
      UnsignedField tag{0, llvm::dwarf::DW_TAG_hi_user};
      StringField name;
      MetadataField file;
      UnsignedField line{0, UINT32_MAX};
      MetadataField scope;
      MetadataField baseType;
      UnsignedField size{0, UINT64_MAX};
      UnsignedField align{0, UINT32_MAX};
      UnsignedField offset{0, UINT64_MAX};
      FlagsField flags;
      MetadataField elements;
      UnsignedField runtimeLang{0, llvm::dwarf::DW_LANG_hi_user};
      MetadataField vtableHolder;
      MetadataField templateParams;
      StringField identifier;
      MetadataField discriminator;
      MetadataField dataLocation;
      MetadataField associated;
      MetadataField allocated;
      SignedOrMetadataField rank;
      MetadataField annotations;
      const char* closing = readFields([&](std::string_view label)
      {
        if (label == "tag")
          readTagField(label, tag);
        else if (label == "name")
          readField(label, name);
        else if (label == "flags")
          readField(label, flags);
        else if (label == "identifier")
          readField(label, identifier);
        else if (label == "size")
          readField(label, size);
        else if (label == "elements")
          readField(label, elements);
        else if (label == "baseType")
          readField(label, baseType);
        else if (label == "vtableHolder")
          readField(label, vtableHolder);
        else if (label == "file")
          readField(label, file);
        else if (label == "line")
          readField(label, line);
        else if (label == "scope")
          readField(label, scope);
        else if (label == "align")
          readField(label, align);
        else if (label == "offset")
          readField(label, offset);
        else if (label == "runtimeLang")
          readLanguageField(label, runtimeLang);
        else if (label == "templateParams")
          readField(label, templateParams);
        else if (label == "discriminator")
          readField(label, discriminator);
        else if (label == "dataLocation")
          readField(label, dataLocation);
        else if (label == "associated")
          readField(label, associated);
        else if (label == "allocated")
          readField(label, allocated);
        else if (label == "rank")
          readField(label, rank);
        else if (label == "annotations")
          readField(label, annotations);
        else
          return false;
        return true;
      });
      require(closing, tag.seen, "tag");
      llvm::Metadata* rankValue = nullptr;
      if (rank.is == SignedOrMetadataField::Is::Number)
        rankValue =
          llvm::ConstantAsMetadata::get(llvm::ConstantInt::getSigned(llvm::Type::getInt64Ty(context), rank.number.value));
      else if (rank.is == SignedOrMetadataField::Is::Metadata)
        rankValue = rank.metadata.value;
      if (identifier.value)
        if (llvm::DICompositeType* odr = llvm::DICompositeType::buildODRType(
              context, *identifier.value, unsigned(tag.value), name.value, file.value, unsigned(line.value), scope.value,
              baseType.value, size.value, uint32_t(align.value), offset.value, flags.value, elements.value,
              unsigned(runtimeLang.value), vtableHolder.value, templateParams.value, discriminator.value, dataLocation.value,
              associated.value, allocated.value, rankValue, annotations.value))
          return odr;
      if (isDistinct)
        return llvm::DICompositeType::getDistinct(context, unsigned(tag.value), name.value, file.value, unsigned(line.value),
                                                  scope.value, baseType.value, size.value, uint32_t(align.value), offset.value,
                                                  flags.value, elements.value, unsigned(runtimeLang.value), vtableHolder.value,
                                                  templateParams.value, identifier.value, discriminator.value, dataLocation.value,
                                                  associated.value, allocated.value, rankValue, annotations.value);
      return llvm::DICompositeType::get(context, unsigned(tag.value), name.value, file.value, unsigned(line.value), scope.value,
                                        baseType.value, size.value, uint32_t(align.value), offset.value, flags.value,
                                        elements.value, unsigned(runtimeLang.value), vtableHolder.value, templateParams.value,
                                        identifier.value, discriminator.value, dataLocation.value, associated.value,
                                        allocated.value, rankValue, annotations.value);
    }

    llvm::MDNode* readDISubroutineType(bool isDistinct)
    {
      FlagsField flags;
      UnsignedField cc{0, llvm::dwarf::DW_CC_hi_user};
      MetadataField typeArray;
      const char* closing = readFields([&](std::string_view label)
      {
        if (label == "types")
          readField(label, typeArray);
        else if (label == "flags")
          readField(label, flags);
        else if (label == "cc")
          readCallingConventionField(label, cc);
        else
          return false;
        return true;
      });
      require(closing, typeArray.seen, "types");
      if (isDistinct)
        return llvm::DISubroutineType::getDistinct(context, flags.value, uint8_t(cc.value), typeArray.value);
      return llvm::DISubroutineType::get(context, flags.value, uint8_t(cc.value), typeArray.value);
    }

    llvm::MDNode* readDIFile(bool isDistinct)
    {
      StringField filename;
      StringField directory;
      ChecksumKindField checksumkind;
      StringField checksum;
      StringField source;
      const char* closing = readFields([&](std::string_view label)
      {
        if (label == "filename")
          readField(label, filename);
        else if (label == "directory")
          readField(label, directory);
        else if (label == "checksumkind")
          readField(label, checksumkind);
        else if (label == "checksum")
          readField(label, checksum);
        else if (label == "source")
          readField(label, source);
        else
          return false;
        return true;
      });
      require(closing, filename.seen, "filename");
      require(closing, directory.seen, "directory");
      std::optional<llvm::DIFile::ChecksumInfo<llvm::MDString*>> checksumInfo;
      if (checksumkind.seen && checksum.seen)
        checksumInfo.emplace(checksumkind.value, checksum.value);
      else if (checksumkind.seen || checksum.seen)
        fail(closing, "'checksumkind' and 'checksum' must be provided together");
      llvm::MDString* sourceValue = source.seen ? source.value : nullptr;
      if (isDistinct)
        return llvm::DIFile::getDistinct(context, filename.value, directory.value, checksumInfo, sourceValue);
      return llvm::DIFile::get(context, filename.value, directory.value, checksumInfo, sourceValue);
    }

    llvm::MDNode* readDICompileUnit(const char* at, bool isDistinct)
    {
      if (!isDistinct)
        fail(at, "missing 'distinct', required for !DICompileUnit");
      UnsignedField language{0, llvm::dwarf::DW_LANG_hi_user};
      MetadataField file{nullptr, false};
      StringField producer;
      BoolField isOptimized;
      StringField flags;
      UnsignedField runtimeVersion{0, UINT32_MAX};
      StringField splitDebugFilename;
      UnsignedField emissionKind{0, llvm::DICompileUnit::LastEmissionKind};
      MetadataField enums;
      MetadataField retainedTypes;
      MetadataField globalVariables;
      MetadataField imports;
      MetadataField macros;
      UnsignedField dwoId;
      BoolField splitDebugInlining{true};
      BoolField debugInfoForProfiling{false};
      UnsignedField nameTableKind{0, unsigned(llvm::DICompileUnit::DebugNameTableKind::LastDebugNameTableKind)};
      BoolField rangesBaseAddress{false};
      StringField sysroot;
      StringField sdk;
      const char* closing = readFields([&](std::string_view label)
      {
        if (label == "language")
          readLanguageField(label, language);
        else if (label == "file")
          readField(label, file);
        else if (label == "producer")
          readField(label, producer);
        else if (label == "isOptimized")
          readField(label, isOptimized);
        else if (label == "flags")
          readField(label, flags);
        else if (label == "runtimeVersion")
          readField(label, runtimeVersion);
        else if (label == "splitDebugFilename")
          readField(label, splitDebugFilename);
        else if (label == "emissionKind")
          readEmissionKindField(label, emissionKind);
        else if (label == "enums")
          readField(label, enums);
        else if (label == "retainedTypes")
          readField(label, retainedTypes);
        else if (label == "globals")
          readField(label, globalVariables);
        else if (label == "imports")
          readField(label, imports);
        else if (label == "macros")
          readField(label, macros);
        else if (label == "dwoId")
          readField(label, dwoId);
        else if (label == "splitDebugInlining")
          readField(label, splitDebugInlining);
        else if (label == "debugInfoForProfiling")
          readField(label, debugInfoForProfiling);
        else if (label == "nameTableKind")
          readNameTableKindField(label, nameTableKind);
        else if (label == "rangesBaseAddress")
          readField(label, rangesBaseAddress);
        else if (label == "sysroot")
          readField(label, sysroot);
        else if (label == "sdk")
          readField(label, sdk);
        else
          return false;
        return true;
      });
      require(closing, language.seen, "language");
      require(closing, file.seen, "file");
      return llvm::DICompileUnit::getDistinct(context, unsigned(language.value), file.value, producer.value, isOptimized.value,
                                              flags.value, unsigned(runtimeVersion.value), splitDebugFilename.value,
                                              unsigned(emissionKind.value), enums.value, retainedTypes.value,
                                              globalVariables.value, imports.value, macros.value, dwoId.value,
                                              splitDebugInlining.value, debugInfoForProfiling.value,
                                              unsigned(nameTableKind.value), rangesBaseAddress.value, sysroot.value, sdk.value);
    }

    llvm::MDNode* readDISubprogram(const char* at, bool isDistinct)
    {
      MetadataField scope;
      StringField name;
      StringField linkageName;
      MetadataField file;
      UnsignedField line{0, UINT32_MAX};
      MetadataField type;
      BoolField isLocal;
      BoolField isDefinition{true};
      UnsignedField scopeLine{0, UINT32_MAX};
      MetadataField containingType;
      UnsignedField virtuality{0, llvm::dwarf::DW_VIRTUALITY_max};
      UnsignedField virtualIndex{0, UINT32_MAX};
      SignedField thisAdjustment{0, INT32_MIN, INT32_MAX};
      FlagsField flags;
      SubprogramFlagsField spFlags;
      BoolField isOptimized;
      MetadataField unit;
      MetadataField templateParams;
      MetadataField declaration;
      MetadataField retainedNodes;
      MetadataField thrownTypes;
      MetadataField annotations;
      StringField targetFuncName;
      readFields([&](std::string_view label)
      {
        if (label == "name")
          readField(label, name);
        else if (label == "scope")
          readField(label, scope);
        else if (label == "file")
          readField(label, file);
        else if (label == "line")
          readField(label, line);
        else if (label == "type")
          readField(label, type);
        else if (label == "scopeLine")
          readField(label, scopeLine);
        else if (label == "spFlags")
          readField(label, spFlags);
        else if (label == "unit")
          readField(label, unit);
        else if (label == "flags")
          readField(label, flags);
        else if (label == "linkageName")
          readField(label, linkageName);
        else if (label == "isLocal")
          readField(label, isLocal);
        else if (label == "isDefinition")
          readField(label, isDefinition);
        else if (label == "containingType")
          readField(label, containingType);
        else if (label == "virtuality")
          readVirtualityField(label, virtuality);
        else if (label == "virtualIndex")
          readField(label, virtualIndex);
        else if (label == "thisAdjustment")
          readField(label, thisAdjustment);
        else if (label == "isOptimized")
          readField(label, isOptimized);
        else if (label == "templateParams")
          readField(label, templateParams);
        else if (label == "declaration")
          readField(label, declaration);
        else if (label == "retainedNodes")
          readField(label, retainedNodes);
        else if (label == "thrownTypes")
          readField(label, thrownTypes);
        else if (label == "annotations")
          readField(label, annotations);
        else if (label == "targetFuncName")
          readField(label, targetFuncName);
        else
          return false;
        return true;
      });
      llvm::DISubprogram::DISPFlags subprogramFlags =
        spFlags.seen
          ? spFlags.value
          : llvm::DISubprogram::toSPFlags(isLocal.value, isDefinition.value, isOptimized.value, unsigned(virtuality.value));
      if ((subprogramFlags & llvm::DISubprogram::SPFlagDefinition) && !isDistinct)
        fail(at, "missing 'distinct', required for !DISubprogram that is a Definition");
      if (isDistinct)
        return llvm::DISubprogram::getDistinct(context, scope.value, name.value, linkageName.value, file.value,
                                               unsigned(line.value), type.value, unsigned(scopeLine.value), containingType.value,
                                               unsigned(virtualIndex.value), int(thisAdjustment.value), flags.value,
                                               subprogramFlags, unit.value, templateParams.value, declaration.value,
                                               retainedNodes.value, thrownTypes.value, annotations.value, targetFuncName.value);
      return llvm::DISubprogram::get(context, scope.value, name.value, linkageName.value, file.value, unsigned(line.value),
                                     type.value, unsigned(scopeLine.value), containingType.value, unsigned(virtualIndex.value),
                                     int(thisAdjustment.value), flags.value, subprogramFlags, unit.value, templateParams.value,
                                     declaration.value, retainedNodes.value, thrownTypes.value, annotations.value,
                                     targetFuncName.value);
    }

    llvm::MDNode* readDILexicalBlock(bool isDistinct)
    {
      MetadataField scope{nullptr, false};
      MetadataField file;
      UnsignedField line{0, UINT32_MAX};
      UnsignedField column{0, UINT16_MAX};
      const char* closing = readFields([&](std::string_view label)
      {
        if (label == "scope")
          readField(label, scope);
        else if (label == "file")
          readField(label, file);
        else if (label == "line")
          readField(label, line);
        else if (label == "column")
          readField(label, column);
        else
          return false;
        return true;
      });
      require(closing, scope.seen, "scope");
      if (isDistinct)
        return llvm::DILexicalBlock::getDistinct(context, scope.value, file.value, unsigned(line.value), unsigned(column.value));
      return llvm::DILexicalBlock::get(context, scope.value, file.value, unsigned(line.value), unsigned(column.value));
    }

    llvm::MDNode* readDIEnumerator(bool isDistinct)
    {
      StringField name;
      IntegerField value;
      BoolField isUnsigned{false};
      const char* closing = readFields([&](std::string_view label)
      {
        if (label == "name")
          readField(label, name);
        else if (label == "value")
          readField(label, value);
        else if (label == "isUnsigned")
          readField(label, isUnsigned);
        else
          return false;
        return true;
      });
      require(closing, name.seen, "name");
      require(closing, value.seen, "value");
      if (isUnsigned.value && value.value.isNegative())
        fail(closing, "unsigned enumerator with negative value");
      // (As LLParser: an unsigned value with its top bit set gets a bit more, so that it is not negative where the
      // enumerator is signed.)
      llvm::APSInt adjusted(value.value);
      if (!isUnsigned.value && value.value.isUnsigned() && value.value.isSignBitSet())
        adjusted = adjusted.zext(adjusted.getBitWidth() + 1);
      if (isDistinct)
        return llvm::DIEnumerator::getDistinct(context, adjusted, isUnsigned.value, name.value);
      return llvm::DIEnumerator::get(context, adjusted, isUnsigned.value, name.value);
    }

    llvm::MDNode* readDIGlobalVariableExpression(bool isDistinct)
    {
      MetadataField var;
      MetadataField expr;
      const char* closing = readFields([&](std::string_view label)
      {
        if (label == "var")
          readField(label, var);
        else if (label == "expr")
          readField(label, expr);
        else
          return false;
        return true;
      });
      require(closing, var.seen, "var");
      require(closing, expr.seen, "expr");
      if (isDistinct)
        return llvm::DIGlobalVariableExpression::getDistinct(context, var.value, expr.value);
      return llvm::DIGlobalVariableExpression::get(context, var.value, expr.value);
    }

    llvm::MDNode* readDIGlobalVariable(bool isDistinct)
    {
      StringField name{nullptr, false};
      MetadataField scope;
      StringField linkageName;
      MetadataField file;
      UnsignedField line{0, UINT32_MAX};
      MetadataField type;
      BoolField isLocal;
      BoolField isDefinition{true};
      MetadataField templateParams;
      MetadataField declaration;
      UnsignedField align{0, UINT32_MAX};
      MetadataField annotations;
      readFields([&](std::string_view label)
      {
        if (label == "name")
          readField(label, name);
        else if (label == "scope")
          readField(label, scope);
        else if (label == "linkageName")
          readField(label, linkageName);
        else if (label == "file")
          readField(label, file);
        else if (label == "line")
          readField(label, line);
        else if (label == "type")
          readField(label, type);
        else if (label == "isLocal")
          readField(label, isLocal);
        else if (label == "isDefinition")
          readField(label, isDefinition);
        else if (label == "templateParams")
          readField(label, templateParams);
        else if (label == "declaration")
          readField(label, declaration);
        else if (label == "align")
          readField(label, align);
        else if (label == "annotations")
          readField(label, annotations);
        else
          return false;
        return true;
      });
      if (isDistinct)
        return llvm::DIGlobalVariable::getDistinct(context, scope.value, name.value, linkageName.value, file.value,
                                                   unsigned(line.value), type.value, isLocal.value, isDefinition.value,
                                                   declaration.value, templateParams.value, uint32_t(align.value),
                                                   annotations.value);
      return llvm::DIGlobalVariable::get(context, scope.value, name.value, linkageName.value, file.value, unsigned(line.value),
                                         type.value, isLocal.value, isDefinition.value, declaration.value, templateParams.value,
                                         uint32_t(align.value), annotations.value);
    }

    llvm::MDNode* readDISubrange(bool isDistinct)
    {
      SignedOrMetadataField count{SignedField{-1, -1, INT64_MAX}, MetadataField{nullptr, false}};
      SignedOrMetadataField lowerBound;
      SignedOrMetadataField upperBound;
      SignedOrMetadataField stride;
      readFields([&](std::string_view label)
      {
        if (label == "count")
          readField(label, count);
        else if (label == "lowerBound")
          readField(label, lowerBound);
        else if (label == "upperBound")
          readField(label, upperBound);
        else if (label == "stride")
          readField(label, stride);
        else
          return false;
        return true;
      });
      auto toMetadata = [&](const SignedOrMetadataField& bound) -> llvm::Metadata*
      {
        if (bound.is == SignedOrMetadataField::Is::Number)
          return llvm::ConstantAsMetadata::get(llvm::ConstantInt::getSigned(llvm::Type::getInt64Ty(context), bound.number.value));
        if (bound.is == SignedOrMetadataField::Is::Metadata)
          return bound.metadata.value;
        return nullptr;
      };
      llvm::Metadata* countValue = toMetadata(count);
      llvm::Metadata* lowerValue = toMetadata(lowerBound);
      llvm::Metadata* upperValue = toMetadata(upperBound);
      llvm::Metadata* strideValue = toMetadata(stride);
      if (isDistinct)
        return llvm::DISubrange::getDistinct(context, countValue, lowerValue, upperValue, strideValue);
      return llvm::DISubrange::get(context, countValue, lowerValue, upperValue, strideValue);
    }

    llvm::MDNode* readDIBasicType(bool isDistinct)
    {
      UnsignedField tag{llvm::dwarf::DW_TAG_base_type, llvm::dwarf::DW_TAG_hi_user};
      StringField name;
      UnsignedField size{0, UINT64_MAX};
      UnsignedField align{0, UINT32_MAX};
      UnsignedField encoding{0, llvm::dwarf::DW_ATE_hi_user};
      FlagsField flags;
      readFields([&](std::string_view label)
      {
        if (label == "name")
          readField(label, name);
        else if (label == "size")
          readField(label, size);
        else if (label == "encoding")
          readEncodingField(label, encoding);
        else if (label == "tag")
          readTagField(label, tag);
        else if (label == "align")
          readField(label, align);
        else if (label == "flags")
          readField(label, flags);
        else
          return false;
        return true;
      });
      if (isDistinct)
        return llvm::DIBasicType::getDistinct(context, unsigned(tag.value), name.value, size.value, uint32_t(align.value),
                                              unsigned(encoding.value), flags.value);
      return llvm::DIBasicType::get(context, unsigned(tag.value), name.value, size.value, uint32_t(align.value),
                                    unsigned(encoding.value), flags.value);
    }

    // The top level (LLParser's parseTopLevelEntities, parseNamedType).

    // `%name = type ...` (parseNamedType, parseStructDefinition), at the '%'.
    void readNamedType()
    {
      const char* at = p;
      Name name = readName();
      if (name.number >= 0)
        notRead(at, "a numbered type");
      need('=', "expected '=' after name");
      needWord("type", "expected 'type' after name");
      bool made = false;
      TypeEntry& entry = types.insert(name.text, name.hash, made);
      if (!made && !entry.forwardAt)
        fail(at, "redefinition of type");
      if (eatWord("opaque"))
      {
        entry.forwardAt = nullptr;
        if (!entry.type)
          entry.type = llvm::StructType::create(context, ref(name.text));
        return;
      }
      bool packed = eat('<');
      if (peek() != '{')
        notRead(p, "a type alias");
      p++;
      entry.forwardAt = nullptr;
      if (!entry.type)
        entry.type = llvm::StructType::create(context, ref(name.text));
      auto* structType = llvm::cast<llvm::StructType>(entry.type);
      // (The body's types may add entries to the table, which moves `entry`.)
      llvm::SmallVector<llvm::Type*, 8> body = readStructBody();
      if (packed)
        need('>', "expected '>' in packed struct");
      structType->setBody(body, packed);
    }

    // A top-level entity (parseTopLevelEntities' switch), at its first character.
    void readTopLevelEntity()
    {
      switch (*p)
      {
        case '%':
          readNamedType();
          return;
        case '@':
          readNamedGlobal();
          return;
        case '$':
          readComdat();
          return;
        case '!':
          if (isMetadataNameStart(p[1]))
            readNamedMetadata();
          else
            readStandaloneMetadata();
          return;
        case '^':
          notRead(p, "a summary entry");
        default:
          break;
      }
      std::string_view word = peekWord();
      if (word == "define")
        readDefine();
      else if (word == "declare")
        readDeclare();
      else if (word == "attributes")
        readAttributeGroup();
      else if (word == "module")
        readModuleAsm();
      else if (word == "uselistorder" || word == "uselistorder_bb")
        notRead(p, "a uselistorder directive");
      else
        fail(p, "expected top-level entity");
    }

    // `module asm "..."` (parseModuleAsm), at `module`.
    void readModuleAsm()
    {
      p += 6;
      needWord("asm", "expected 'module asm'");
      module.appendModuleInlineAsm(ref(readString()));
    }

    // The end of the module (LLParser's validateEndOfModule), in its order: what the module's attribute groups give the
    // functions, calls and globals that name them; the undefined, an error; intrinsics declared for the calls of the ones
    // the text does not declare; metadata cycles resolved; LLVM's upgrades.
    void finishModule()
    {
      // (LLParser goes over every function and call, and over the globals with attributes; for the ones that name no
      // group it sets the attributes they have.)
      for (const GroupReference& reference : groupReferences)
        applyGroups(reference.value, reference.groups);
      types.forEach([&](std::string_view name, TypeEntry& entry)
      {
        if (entry.forwardAt)
          fail(entry.forwardAt, "use of undefined type named " + quoted("", name));
      });
      if (forwardComdats)
        comdats.forEach([&](std::string_view name, ComdatEntry& entry)
        {
          if (entry.forwardAt)
            fail(entry.forwardAt, "use of undefined comdat " + quoted("$", name));
        });
      if (forwardGlobals)
        declareIntrinsics();
      if (forwardMetadata.size())
      {
        uint32_t first = UINT32_MAX;
        for (auto& [id, forward] : forwardMetadata)
          first = std::min(first, id);
        fail(forwardMetadata[first].at, "use of undefined metadata '!" + std::to_string(first) + "'");
      }
      for (MetadataEntry& entry : numberedMetadata)
        if (entry.node && !entry.node->isResolved())
          entry.node->resolveCycles();
      for (llvm::Function& function : llvm::make_early_inc_range(module))
        llvm::UpgradeCallsToIntrinsic(&function);
      llvm::UpgradeDebugInfo(module);
      llvm::UpgradeModuleFlags(module);
      llvm::UpgradeSectionAttributes(module);
      module.setIsNewDbgInfoFormat(UseNewDbgInfoFormat);
    }

    // The attribute groups `ids`, added to the attributes of `value`, a function, call or global (validateEndOfModule's
    // ForwardRefAttrGroups).
    void applyGroups(llvm::Value* value, const std::vector<unsigned>& ids)
    {
      llvm::AttrBuilder groups(context);
      for (unsigned id : ids)
      {
        auto found = attributeGroups.find(id);
        if (found != attributeGroups.end())
          groups.merge(found->second);
      }
      if (auto* function = llvm::dyn_cast<llvm::Function>(value))
      {
        llvm::AttributeList list = function->getAttributes();
        llvm::AttrBuilder functionAttributes(context, list.getFnAttrs());
        list = list.removeFnAttributes(context);
        functionAttributes.merge(groups);
        if (llvm::MaybeAlign alignment = functionAttributes.getAlignment())
        {
          function->setAlignment(*alignment);
          functionAttributes.removeAttribute(llvm::Attribute::Alignment);
        }
        list = list.addFnAttributes(context, functionAttributes);
        function->setAttributes(list);
      }
      else if (auto* call = llvm::dyn_cast<llvm::CallBase>(value))
      {
        llvm::AttributeList list = call->getAttributes();
        llvm::AttrBuilder functionAttributes(context, list.getFnAttrs());
        list = list.removeFnAttributes(context);
        functionAttributes.merge(groups);
        list = list.addFnAttributes(context, functionAttributes);
        call->setAttributes(list);
      }
      else
      {
        auto* global = llvm::cast<llvm::GlobalVariable>(value);
        llvm::AttrBuilder attributes(context, global->getAttributes());
        attributes.merge(groups);
        global->setAttributes(llvm::AttributeSet::get(context, attributes));
      }
    }

    // The globals used and not defined: an intrinsic's (`llvm.` and a name LLVM knows) declared, one declaration for each
    // overload its calls use, in the order of the names (LLParser's ForwardRefVals is a std::map); any other, an error.
    void declareIntrinsics()
    {
      std::vector<std::pair<std::string_view, GlobalEntry*>> forward;
      globals.forEach([&](std::string_view name, GlobalEntry& entry)
      {
        if (entry.forwardAt)
          forward.push_back({name, &entry});
      });
      std::sort(forward.begin(), forward.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
      for (auto& [name, entry] : forward)
      {
        if (name.substr(0, 5) != "llvm.")
          continue;
        llvm::Intrinsic::ID id = llvm::Function::lookupIntrinsicID(ref(name));
        if (id == llvm::Intrinsic::not_intrinsic)
          continue;
        for (llvm::Use& use : llvm::make_early_inc_range(entry->value->uses()))
        {
          auto* call = llvm::dyn_cast<llvm::CallBase>(use.getUser());
          if (!call || !call->isCallee(&use))
            fail(entry->forwardAt, "intrinsic can only be used as callee");
          llvm::SmallVector<llvm::Type*> overloadTypes;
          if (!llvm::Intrinsic::getIntrinsicSignature(id, call->getFunctionType(), overloadTypes))
            fail(entry->forwardAt, "invalid intrinsic signature");
          use.set(llvm::Intrinsic::getDeclaration(&module, id, overloadTypes));
        }
        entry->value->eraseFromParent();
        entry->value = nullptr;
        entry->forwardAt = nullptr;
        forwardGlobals--;
      }
      for (auto& [name, entry] : forward)
        if (entry->forwardAt)
          fail(entry->forwardAt, "use of undefined value " + quoted("@", name));
    }

    // What the reader keeps (LLParser's tables).

    struct TypeEntry
    {
      llvm::Type* type = nullptr;
      const char* forwardAt = nullptr; // (where a type used and not yet defined was first used)
    };

    struct GlobalEntry
    {
      llvm::GlobalValue* value = nullptr;
      const char* forwardAt = nullptr; // (a forward reference's placeholder)
    };

    struct ComdatEntry
    {
      llvm::Comdat* comdat = nullptr;
      const char* forwardAt = nullptr;
    };

    struct LocalEntry
    {
      llvm::Value* value = nullptr;
      const char* forwardAt = nullptr; // (a forward reference's placeholder)
    };

    // A forward reference to a numbered local value (ForwardRefValIDs): its placeholder.
    struct ForwardNumbered
    {
      uint32_t id;
      llvm::Value* value;
      const char* at;
    };

    // A forward reference to numbered metadata (ForwardRefMDNodes): its temporary node.
    struct ForwardMetadata
    {
      llvm::TempMDTuple node;
      const char* at = nullptr;
    };

    // Numbered metadata (NumberedMetadata, a std::map of TrackingMDNodeRef): moved, never copied, when the vector grows, so
    // that it keeps its place among the references a node that is not yet resolved tracks.
    struct MetadataEntry
    {
      llvm::TrackingMDNodeRef node;

      MetadataEntry() = default;
      MetadataEntry(MetadataEntry&& other) noexcept : node(std::move(other.node)) {}

      MetadataEntry& operator=(MetadataEntry&& other) noexcept
      {
        this->node = std::move(other.node);
        return *this;
      }
    };

    // The attribute groups a function, call or global names (ForwardRefAttrGroups), where it names any.
    struct GroupReference
    {
      llvm::Value* value;
      std::vector<unsigned> groups;
    };

    // (A larger id than kpp's numbering of a module's metadata gives; it keeps the vector of numbered metadata small.)
    static constexpr uint32_t MAX_METADATA_ID = 1u << 26;
    // (The same for a function's numbered local values.)
    static constexpr uint32_t MAX_LOCAL_ID = 1u << 24;

    const char* start;
    const char* p;
    const char* end;
    llvm::Module& module;
    llvm::LLVMContext& context;
    llvm::BumpPtrAllocator arena;
    NameTable<TypeEntry> types;
    NameTable<GlobalEntry> globals;
    NameTable<ComdatEntry> comdats;
    size_t forwardGlobals = 0;
    size_t forwardComdats = 0;
    std::map<unsigned, llvm::AttrBuilder> attributeGroups;
    std::vector<GroupReference> groupReferences;
    std::vector<MetadataEntry> numberedMetadata;
    llvm::DenseMap<uint32_t, ForwardMetadata> forwardMetadata;
    // The function whose body is being read (PerFunctionState), its local values, and the debug records read before the
    // instruction they belong to.
    llvm::Function* currentFunction = nullptr;
    NameTable<LocalEntry> locals;
    size_t forwardLocals = 0;
    std::vector<llvm::Value*> numberedLocals;
    uint32_t nextLocalID = 0;
    std::vector<ForwardNumbered> forwardNumbered;
    std::vector<llvm::DbgRecord*> pendingRecords;
    bool seenDebugRecords = false;
  };

  void Reader::read()
  {
    if (context.shouldDiscardValueNames())
      fail(p, "Can't read textual IR with a Context that discards named Values");
    if (PreserveInputDbgFormat == llvm::cl::boolOrDefault::BOU_TRUE)
      notRead(p, "a module read with -preserve-input-debuginfo-format");
    readTargetDefinitions();
    for (;;)
    {
      skip();
      if (p == end)
        break;
      readTopLevelEntity();
    }
    finishModule();
  }
}

std::unique_ptr<llvm::Module> readIR(std::string_view text, const std::string& name, llvm::LLVMContext& context,
                                     std::string& error)
{
  auto module = std::make_unique<llvm::Module>(name, context);
  try
  {
    Reader reader(text, *module);
    try
    {
      reader.read();
      return module;
    }
    catch (const ReadError& readError)
    {
      error = name + ":" + reader.where(readError.at) + ": " + readError.message;
    }
  }
  catch (const ReadError& readError)
  {
    error = name + ": " + readError.message;
  }
  return nullptr;
}

#endif
