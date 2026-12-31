// kir's reader of the IR text kpp's code generation writes (readModule). It reads the module in three passes: the
// module's declarations (types, comdats, globals' and functions' headers, attribute groups, metadata as each node's
// text), then what names a global (initializers, aliasees, personalities), then the functions' bodies. It reads what
// kpp writes, not every IR text: anything else is an error, and the caller reads that module with LLVM.
//
// What it checks of the IR, as LLVM's parser does: every name is defined, once; every operand has the type its
// instruction says; each block ends in one terminator. (kir's verify checks more, as LLVM's verifier does: KirVerify.cpp.)
#include "Kir.hpp"
#include "KirNames.hpp"

#include <algorithm>
#include <cstdio>

namespace kir
{
  namespace
  {
    struct Failure
    {
      const char* at;
      std::string message;
    };

    bool isDigit(char c) { return c >= '0' && c <= '9'; }
    bool isAlpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
    bool isWordChar(char c) { return isAlpha(c) || isDigit(c) || c == '_'; }
    bool isNameStart(char c) { return isAlpha(c) || c == '-' || c == '$' || c == '.' || c == '_'; }
    bool isNameChar(char c) { return isWordChar(c) || c == '-' || c == '$' || c == '.'; }
    bool isHexDigit(char c) { return isDigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
    unsigned hexValue(char c) { return isDigit(c) ? unsigned(c - '0') : unsigned((c | 0x20) - 'a' + 10); }

    // A name after its sigil: its text (unescaped where it was quoted) and its hash.
    struct Name
    {
      std::string_view text;
      uint64_t hash = 0;
    };

    // A use of a local value before its definition: a stand-in among the operands, replaced where the value is defined.
    struct Patch
    {
      Value** slot;
      Instruction* user;
      Patch* next;
    };

    struct Forward : Value
    {
      explicit Forward(Type* type) : Value(MemoryUseVal, type) {}
      Patch* patches = nullptr;
      const char* at = nullptr;
    };

    struct Local
    {
      Value* value = nullptr;
      Forward* forward = nullptr;
      BasicBlock* block = nullptr;
      bool blockDefined = false;
    };

    // What a global variable's or alias's line holds past its type, read in the second pass.
    constexpr uint32_t NONE = ~0u; // (no node: an attachment left out)

    struct Deferred
    {
      GlobalValue* value;
      const char* at;
      bool initializer; // (a variable's: one follows)
      uint32_t part;    // (the piece at is in: Reader::Part)
    };

    struct Personality
    {
      Function* function;
      Name name;
      const char* at;
    };

    // A function's or a call's attributes while they are read: the function's, the result's, each parameter's.
    struct AttributeSets
    {
      AttributeSet function;
      AttributeSet result;
      std::vector<AttributeSet> parameters;

      bool empty() const
      {
        if (!function.empty() || !result.empty())
          return false;
        for (const AttributeSet& set : parameters)
          if (!set.empty() || set.alignment || set.dereferenceable || set.stackAlignment)
            return false;
        return true;
      }
    };

    class Reader
    {
    public:
      Reader(Module& module, std::string_view text)
        : module(module), arena(module.arena), types(module.types), start(text.data()), p(text.data()),
          end(text.data() + text.size())
      {
        parts.push_back({start, end, 0, nullptr});
        voidTy = types.voidType();
        ptrTy = types.pointerType();
        i1 = types.integerType(1);
        i8 = types.integerType(8);
        i32 = types.integerType(32);
        i64 = types.integerType(64);
      }

      // A module's pieces (ModulePieces), read in the order of its text, each where it is: a definition's own metadata ids
      // numbered from its base, the placeholders through the pieces' tables, and attributes (the driver's: forTarget) given
      // to every function defined, as the text has them after its parameters.
      void fromPieces(const ModulePieces& pieces, std::string_view attributes)
      {
        parts.clear();
        auto add = [&](std::string_view text, uint32_t base, size_t firstBodyEnd = 0)
        {
          if (!text.empty())
            parts.push_back({text.data(), text.data() + text.size(), base, firstBodyEnd ? text.data() + firstBodyEnd - 2 : nullptr});
        };
        add(pieces.head, 0);
        add(pieces.metadata, 0);
        for (const ModulePieces::Definition& d : pieces.definitions)
          add(d.text, d.base, d.text.bodyEnds().first);
        add(pieces.tail, 0);
        placeholders = pieces.placeholders ? &pieces : nullptr;
        definedAttributes = attributes;
      }

      void read()
      {
        for (uint32_t i = 0; i < parts.size(); ++i)
        {
          enter(i);
          p = start;
          readDeclarations();
        }
        for (const Deferred& deferred : deferredGlobals)
        {
          enter(deferred.part);
          readDeferred(deferred);
        }
        for (const Personality& personality : personalities)
        {
          GlobalValue* value = global(personality.name, personality.at);
          personality.function->personality = value;
        }
        for (Function* function : module.functions)
          if (function->defined)
          {
            enter(functionParts[function->index]);
            readBody(*function);
          }
      }

      std::string where(const char* at) const
      {
        const Part* in = nullptr;
        for (const Part& part : parts)
          if (at >= part.start && at <= part.end)
            in = &part;
        if (!in)
          return "?";
        size_t line = 1 + size_t(std::count(in->start, at, '\n'));
        const char* lineStart = at;
        while (lineStart > in->start && lineStart[-1] != '\n')
          lineStart--;
        std::string place = std::to_string(line) + ":" + std::to_string(at - lineStart + 1);
        return parts.size() > 1 ? "piece " + std::to_string(in - parts.data()) + ", " + place : place;
      }

    private:
      [[noreturn]] void fail(const char* at, std::string message) { throw Failure{at, std::move(message)}; }

      // Lexing.

      // Spaces and a comment, within the line: every entity of kpp's text is a line (a switch's cases and a body's
      // lines aside), so that a declaration's end is its line's.
      void skip()
      {
        for (;;)
        {
          char c = *p;
          if (c == ' ' || c == '\t' || c == '\r')
            p++;
          else if (c == ';')
            while (p != end && *p != '\n')
              p++;
          else
            return;
        }
      }

      // Spaces, comments and line ends.
      void skipLines()
      {
        for (;;)
        {
          skip();
          if (*p == '\n')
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

      void need(char c, const char* what)
      {
        if (!eat(c))
          fail(p, std::string("expected ") + what);
      }

      // The keyword at p: letters, digits and '_', from a letter or '_'.
      std::string_view peekWord()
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

      std::string_view takeWord()
      {
        std::string_view word = peekWord();
        p += word.size();
        return word;
      }

      bool eatWord(std::string_view word)
      {
        std::string_view next = peekWord();
        if (next != word)
          return false;
        p += next.size();
        return true;
      }

      void needWord(std::string_view word)
      {
        if (!eatWord(word))
          fail(p, "expected '" + std::string(word) + "'");
      }

      std::string_view unescape(std::string_view raw)
      {
        const char* backslash = static_cast<const char*>(memchr(raw.data(), '\\', raw.size()));
        if (!backslash)
          return raw;
        char* out = static_cast<char*>(arena.allocate(raw.size() + 1, 1));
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
        out[length] = 0;
        return std::string_view(out, length);
      }

      // The name after the sigil at p.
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
        }
        else if (isNameStart(*p) || isDigit(*p))
        {
          const char* from = p;
          do
            p++;
          while (isNameChar(*p));
          name.text = std::string_view(from, size_t(p - from));
        }
        else
          fail(sigil, std::string("expected a name after '") + *sigil + "'");
        name.hash = NameHash::hash(name.text.data(), name.text.size());
        return name;
      }

      std::string_view readString()
      {
        if (peek() != '"')
          fail(p, "expected a string");
        const char* close = static_cast<const char*>(memchr(p + 1, '"', size_t(end - p - 1)));
        if (!close)
          fail(p, "end of file in a string");
        std::string_view raw(p + 1, size_t(close - p - 1));
        p = close + 1;
        return unescape(raw);
      }

      uint64_t readUnsigned()
      {
        skip();
        if (!isDigit(*p))
          fail(p, "expected an unsigned integer");
        uint64_t value = 0;
        while (isDigit(*p))
        {
          uint64_t next = value * 10 + unsigned(*p - '0');
          if (next / 10 != value)
            fail(p, "an integer too large");
          value = next;
          p++;
        }
        return value;
      }

      // Types.

      Type* readType()
      {
        skip();
        const char* at = p;
        Type* type = nullptr;
        switch (*p)
        {
          case 'i':
            if (isDigit(p[1]))
            {
              p++;
              uint64_t bits = readUnsigned();
              if (bits == 0 || bits > (1u << 23))
                fail(at, "an integer type's width out of range");
              type = types.integerType(uint32_t(bits));
            }
            break;
          case 'p':
            if (p[1] == 't' && p[2] == 'r' && !isWordChar(p[3]))
            {
              p += 3;
              type = ptrTy;
            }
            break;
          case '%':
          {
            Name name = readName();
            bool made = false;
            StructType*& entry = namedTypes.insert(name.text, name.hash, made);
            if (made)
              entry = types.namedStruct(name.text);
            type = entry;
            break;
          }
          case '{':
            p++;
            type = types.structType(readStructBody(), false);
            break;
          case '<':
            p++;
            if (eat('{'))
            {
              type = types.structType(readStructBody(), true);
              need('>', "'>' after a packed struct");
            }
            else
              type = readArrayOrVector(true);
            break;
          case '[':
            p++;
            type = readArrayOrVector(false);
            break;
          default: break;
        }
        if (!type)
        {
          std::string_view word = takeWord();
          if (word == "void")
            type = voidTy;
          else if (word == "double")
            type = types.doubleType();
          else if (word == "float")
            type = types.floatType();
          else if (word == "label")
            type = types.labelType();
          else if (word == "metadata")
            type = types.metadataType();
          else if (word == "token")
            type = types.tokenType();
          else if (word == "half")
            type = types.halfType();
          else if (word == "bfloat")
            type = types.bfloatType();
          else if (word == "x86_fp80")
            type = types.x86fp80Type();
          else if (word == "fp128")
            type = types.fp128Type();
          else
            fail(at, "expected a type");
        }
        // A function type's parameters.
        while (peek() == '(')
          type = readFunctionType(type);
        return type;
      }

      std::vector<Type*> readStructBody()
      {
        std::vector<Type*> elements;
        if (eat('}'))
          return elements;
        do
          elements.push_back(readType());
        while (eat(','));
        need('}', "'}' after a struct's elements");
        return elements;
      }

      Type* readArrayOrVector(bool isVector)
      {
        uint64_t count = readUnsigned();
        needWord("x");
        Type* element = readType();
        need(isVector ? '>' : ']', isVector ? "'>' after a vector type" : "']' after an array type");
        return isVector ? types.vectorType(element, count) : types.arrayType(element, count);
      }

      Type* readFunctionType(Type* result)
      {
        need('(', "'('");
        std::vector<Type*> parameters;
        bool varArg = false;
        if (!eat(')'))
        {
          do
          {
            if (peek() == '.' && p[1] == '.' && p[2] == '.')
            {
              p += 3;
              varArg = true;
              break;
            }
            parameters.push_back(readType());
          } while (eat(','));
          need(')', "')' after a function type's parameters");
        }
        return types.functionType(result, parameters, varArg);
      }

      // Attributes.

      // An attribute's word and its argument at p, into `set`; false where the word is none (p is left there).
      bool readAttribute(AttributeSet& set, bool inFunction)
      {
        skip();
        if (*p == '#')
        {
          if (!inFunction)
            return false;
          p++;
          uint64_t group = readUnsigned();
          if (group >= groups.size() || !groupDefined[group])
          {
            // (groups are defined at the module's top: a reference before its group is read again in the second pass)
            fail(p, "an attribute group used before its definition");
          }
          const AttributeSet& from = groups[group];
          set.kinds |= from.kinds;
          if (from.stackAlignment)
            set.stackAlignment = from.stackAlignment;
          return true;
        }
        if (*p == '"')
        {
          // (a string attribute: "target-features"="+bmi2", which the back end of the LLVM half reads from the text)
          readString();
          if (eat('='))
            readString();
          return true;
        }
        std::string_view word = peekWord();
        if (word.empty())
          return false;
        Attribute::AttrKind kind = Attribute::None;
        enum class Argument
        {
          None,
          Type,
          Number,     // (N)
          Align,      // align N, align(N)
          Parens,     // (...) skipped
          OptionalParens,
        } argument = Argument::None;
        switch (word[0])
        {
          case 'a':
            if (word == "align")
              kind = Attribute::Alignment, argument = Argument::Align;
            else if (word == "alignstack")
              kind = Attribute::StackAlignment, argument = Argument::Number;
            else if (word == "alwaysinline")
              kind = Attribute::AlwaysInline;
            else if (word == "allocsize")
              kind = Attribute::AllocSize, argument = Argument::Parens;
            else if (word == "allockind")
              kind = Attribute::AllocKind, argument = Argument::Parens;
            else if (word == "allocalign")
              kind = Attribute::AllocAlign;
            else if (word == "allocptr")
              kind = Attribute::AllocatedPointer;
            break;
          case 'b':
            if (word == "byval")
              kind = Attribute::ByVal, argument = Argument::Type;
            else if (word == "builtin")
              kind = Attribute::Builtin;
            break;
          case 'c':
            if (word == "cold")
              kind = Attribute::Cold;
            else if (word == "convergent")
              kind = Attribute::Convergent;
            break;
          case 'd':
            if (word == "dereferenceable")
              kind = Attribute::Dereferenceable, argument = Argument::Number;
            else if (word == "dereferenceable_or_null")
              kind = Attribute::DereferenceableOrNull, argument = Argument::Number;
            else if (word == "dead_on_unwind")
              kind = Attribute::DeadOnUnwind;
            break;
          case 'e':
            if (word == "elementtype")
              kind = Attribute::ElementType, argument = Argument::Type;
            break;
          case 'h':
            if (word == "hot")
              kind = Attribute::Hot;
            break;
          case 'i':
            if (word == "inreg")
              kind = Attribute::InReg;
            else if (word == "immarg")
              kind = Attribute::ImmArg;
            else if (word == "inalloca")
              kind = Attribute::InAlloca, argument = Argument::Type;
            else if (word == "initializes")
              kind = Attribute::Initializes, argument = Argument::Parens;
            break;
          case 'm':
            if (word == "memory")
              kind = Attribute::Memory, argument = Argument::Parens;
            else if (word == "mustprogress")
              kind = Attribute::MustProgress;
            else if (word == "minsize")
              kind = Attribute::MinSize;
            break;
          case 'n':
            if (word == "noalias")
              kind = Attribute::NoAlias;
            else if (word == "nocapture")
              kind = Attribute::NoCapture;
            else if (word == "nonnull")
              kind = Attribute::NonNull;
            else if (word == "noundef")
              kind = Attribute::NoUndef;
            else if (word == "noreturn")
              kind = Attribute::NoReturn;
            else if (word == "nounwind")
              kind = Attribute::NoUnwind;
            else if (word == "noinline")
              kind = Attribute::NoInline;
            else if (word == "naked")
              kind = Attribute::Naked;
            else if (word == "noredzone")
              kind = Attribute::NoRedZone;
            else if (word == "nobuiltin")
              kind = Attribute::NoBuiltin;
            else if (word == "noduplicate")
              kind = Attribute::NoDuplicate;
            else if (word == "nofree")
              kind = Attribute::NoFree;
            else if (word == "nosync")
              kind = Attribute::NoSync;
            else if (word == "norecurse")
              kind = Attribute::NoRecurse;
            else if (word == "nomerge")
              kind = Attribute::NoMerge;
            else if (word == "nocf_check")
              kind = Attribute::NoCfCheck;
            else if (word == "null_pointer_is_valid")
              kind = Attribute::NullPointerIsValid;
            else if (word == "nofpclass")
              kind = Attribute::NoFPClass, argument = Argument::Parens;
            else if (word == "noimplicitfloat")
              kind = Attribute::NoImplicitFloat;
            break;
          case 'o':
            if (word == "optnone")
              kind = Attribute::OptimizeNone;
            else if (word == "optsize")
              kind = Attribute::OptimizeForSize;
            break;
          case 'p':
            if (word == "preallocated")
              kind = Attribute::Preallocated, argument = Argument::Type;
            break;
          case 'r':
            if (word == "readonly")
              kind = Attribute::ReadOnly;
            else if (word == "readnone")
              kind = Attribute::ReadNone;
            else if (word == "returned")
              kind = Attribute::Returned;
            else if (word == "returns_twice")
              kind = Attribute::ReturnsTwice;
            else if (word == "range")
              kind = Attribute::Range, argument = Argument::Parens;
            break;
          case 's':
            if (word == "signext")
              kind = Attribute::SExt;
            else if (word == "sret")
              kind = Attribute::StructRet, argument = Argument::Type;
            else if (word == "ssp")
              kind = Attribute::StackProtect;
            else if (word == "sspreq")
              kind = Attribute::StackProtectReq;
            else if (word == "sspstrong")
              kind = Attribute::StackProtectStrong;
            else if (word == "speculatable")
              kind = Attribute::Speculatable;
            else if (word == "swiftself")
              kind = Attribute::SwiftSelf;
            else if (word == "swifterror")
              kind = Attribute::SwiftError;
            else if (word == "sanitize_address")
              kind = Attribute::SanitizeAddress;
            break;
          case 'u':
            if (word == "uwtable")
              kind = Attribute::UWTable, argument = Argument::OptionalParens;
            break;
          case 'w':
            if (word == "willreturn")
              kind = Attribute::WillReturn;
            else if (word == "writeonly")
              kind = Attribute::WriteOnly;
            else if (word == "writable")
              kind = Attribute::Writable;
            break;
          case 'z':
            if (word == "zeroext")
              kind = Attribute::ZExt;
            break;
          default: break;
        }
        if (kind == Attribute::None)
          return false;
        // (`align` after a function's attributes is the function's alignment: readFunctionHeader takes it)
        if (inFunction && kind == Attribute::Alignment)
          return false;
        const char* at = p;
        p += word.size();
        set.add(kind);
        switch (argument)
        {
          case Argument::None: break;
          case Argument::Type:
            if (eat('('))
            {
              set.byValType = readType();
              need(')', "')' after an attribute's type");
            }
            else if (kind != Attribute::ByVal && kind != Attribute::StructRet)
              fail(at, "expected the attribute's type");
            break;
          case Argument::Number:
          {
            need('(', "'(' after the attribute");
            uint64_t value = readUnsigned();
            need(')', "')' after the attribute's number");
            if (kind == Attribute::StackAlignment)
              set.stackAlignment = value;
            else
              set.dereferenceable = value;
            break;
          }
          case Argument::Align:
          {
            bool parens = eat('(');
            uint64_t value = readUnsigned();
            if (parens)
              need(')', "')' after the alignment");
            if (value == 0 || (value & (value - 1)))
              fail(at, "an alignment that is not a power of two");
            set.alignment = value;
            break;
          }
          case Argument::Parens:
          case Argument::OptionalParens:
          {
            if (!eat('('))
            {
              if (argument == Argument::Parens)
                fail(at, "expected '(' after the attribute");
              break;
            }
            int depth = 1;
            while (depth > 0 && p != end)
            {
              if (*p == '(')
                depth++;
              else if (*p == ')')
                depth--;
              else if (*p == '"')
              {
                const char* close = static_cast<const char*>(memchr(p + 1, '"', size_t(end - p - 1)));
                if (!close)
                  fail(p, "end of file in a string");
                p = close;
              }
              p++;
            }
            break;
          }
        }
        return true;
      }

      void readAttributes(AttributeSet& set, bool inFunction)
      {
        while (readAttribute(set, inFunction))
        {
        }
      }

      void readAttributeGroup()
      {
        // attributes #N = { ... }
        const char* at = p;
        needWord("attributes");
        need('#', "'#'");
        uint64_t number = readUnsigned();
        need('=', "'='");
        need('{', "'{'");
        if (number >= groups.size())
        {
          groups.resize(number + 1);
          groupDefined.resize(number + 1);
        }
        AttributeSet set;
        while (peek() != '}')
        {
          if (!readAttribute(set, false))
          {
            if (peekWord() == "align")
            {
              takeWord();
              eat('=');
              readUnsigned();
              continue;
            }
            fail(p, "an attribute group's attribute that kir does not read");
          }
        }
        p++;
        groups[number] = set;
        groupDefined[number] = true;
        module.attributeLines.push_back(std::string_view(at, size_t(p - at)));
      }

      AttributeList makeList(const AttributeSets& sets)
      {
        AttributeList list;
        if (sets.empty())
          return list;
        list.count = unsigned(2 + sets.parameters.size());
        list.sets = arena.array<AttributeSet>(list.count);
        list.sets[0] = sets.function;
        list.sets[1] = sets.result;
        for (size_t i = 0; i < sets.parameters.size(); ++i)
          list.sets[2 + i] = sets.parameters[i];
        return list;
      }

      // Linkage and the like (the words before `global`, `alias`, a function's type).
      struct Linkage
      {
        GlobalValue::LinkageTypes linkage = GlobalValue::ExternalLinkage;
        bool hasLinkage = false;
        bool dsoLocal = false;
        GlobalValue::VisibilityTypes visibility = GlobalValue::DefaultVisibility;
        GlobalValue::DLLStorageClassTypes dll = GlobalValue::DefaultStorageClass;
      };

      Linkage readLinkage()
      {
        Linkage result;
        std::string_view word = peekWord();
        result.hasLinkage = true;
        if (word == "private")
          result.linkage = GlobalValue::PrivateLinkage;
        else if (word == "internal")
          result.linkage = GlobalValue::InternalLinkage;
        else if (word == "weak")
          result.linkage = GlobalValue::WeakAnyLinkage;
        else if (word == "weak_odr")
          result.linkage = GlobalValue::WeakODRLinkage;
        else if (word == "linkonce")
          result.linkage = GlobalValue::LinkOnceAnyLinkage;
        else if (word == "linkonce_odr")
          result.linkage = GlobalValue::LinkOnceODRLinkage;
        else if (word == "available_externally")
          result.linkage = GlobalValue::AvailableExternallyLinkage;
        else if (word == "appending")
          result.linkage = GlobalValue::AppendingLinkage;
        else if (word == "common")
          result.linkage = GlobalValue::CommonLinkage;
        else if (word == "extern_weak")
          result.linkage = GlobalValue::ExternalWeakLinkage;
        else if (word == "external")
          result.linkage = GlobalValue::ExternalLinkage;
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
          result.visibility = word == "default"  ? GlobalValue::DefaultVisibility
                              : word == "hidden" ? GlobalValue::HiddenVisibility
                                                 : GlobalValue::ProtectedVisibility;
          p += word.size();
        }
        word = peekWord();
        if (word == "dllimport" || word == "dllexport")
        {
          result.dll = word == "dllimport" ? GlobalValue::DLLImportStorageClass : GlobalValue::DLLExportStorageClass;
          p += word.size();
        }
        return result;
      }

      // LLVM's rule: a local value is dso_local, as is one of hidden or protected visibility.
      static void applyLinkage(GlobalValue& value, const Linkage& linkage)
      {
        value.linkage = linkage.linkage;
        value.visibility = linkage.visibility;
        value.dllStorage = linkage.dll;
        value.dsoLocal = linkage.dsoLocal || value.hasLocalLinkage() || linkage.visibility != GlobalValue::DefaultVisibility;
      }

      GlobalValue::ThreadLocalMode readThreadLocal()
      {
        if (!eatWord("thread_local"))
          return GlobalValue::NotThreadLocal;
        if (!eat('('))
          return GlobalValue::GeneralDynamicTLSModel;
        std::string_view model = takeWord();
        GlobalValue::ThreadLocalMode mode = model == "localdynamic" ? GlobalValue::LocalDynamicTLSModel
                                            : model == "initialexec" ? GlobalValue::InitialExecTLSModel
                                            : model == "localexec"   ? GlobalValue::LocalExecTLSModel
                                                                     : GlobalValue::NotThreadLocal;
        if (mode == GlobalValue::NotThreadLocal)
          fail(p, "an unknown thread-local model");
        need(')', "')'");
        return mode;
      }

      GlobalValue::UnnamedAddr readUnnamedAddr()
      {
        if (eatWord("unnamed_addr"))
          return GlobalValue::UnnamedAddr::Global;
        if (eatWord("local_unnamed_addr"))
          return GlobalValue::UnnamedAddr::Local;
        return GlobalValue::UnnamedAddr::None;
      }

      CallingConv::ID readCallingConvention()
      {
        std::string_view word = peekWord();
        if (word.empty())
          return CallingConv::C;
        CallingConv::ID convention = ~0u;
        if (word == "ccc")
          convention = CallingConv::C;
        else if (word == "fastcc")
          convention = CallingConv::Fast;
        else if (word == "coldcc")
          convention = CallingConv::Cold;
        else if (word == "x86_stdcallcc")
          convention = CallingConv::X86_StdCall;
        else if (word == "x86_fastcallcc")
          convention = CallingConv::X86_FastCall;
        else if (word == "x86_thiscallcc")
          convention = CallingConv::X86_ThisCall;
        else if (word == "x86_vectorcallcc")
          convention = CallingConv::X86_VectorCall;
        else if (word == "win64cc")
          convention = CallingConv::Win64;
        else if (word == "cc")
        {
          p += 2;
          return CallingConv::ID(readUnsigned());
        }
        if (convention == ~0u)
          return CallingConv::C;
        p += word.size();
        return convention;
      }

      // Globals.

      Comdat* comdat(std::string_view name, uint64_t hash)
      {
        bool made = false;
        Comdat*& entry = comdats.insert(name, hash, made);
        if (made)
        {
          entry = arena.make<Comdat>();
          entry->name = name;
          module.comdats.push_back(entry);
        }
        return entry;
      }

      // `comdat` or `comdat($name)` after a global's other words, or nothing.
      Comdat* readOptionalComdat(const GlobalValue& value)
      {
        if (!eatWord("comdat"))
          return nullptr;
        if (eat('('))
        {
          skip();
          if (*p != '$')
            fail(p, "expected a comdat's name");
          Name name = readName();
          need(')', "')' after a comdat's name");
          return comdat(name.text, name.hash);
        }
        return comdat(value.name, NameHash::hash(value.name.data(), value.name.size()));
      }

      void defineGlobal(const Name& name, GlobalValue* value, const char* at)
      {
        bool made = false;
        GlobalValue*& entry = globals().insert(name.text, name.hash, made);
        if (!made)
          fail(at, "redefinition of global '@" + std::string(name.text) + "'");
        entry = value;
      }

      NameTable<GlobalValue*>& globals() { return module.names->globals; }

      GlobalValue* global(const Name& name, const char* at)
      {
        GlobalValue** found = globals().find(name.text, name.hash);
        if (!found)
          fail(at, "use of undefined value '@" + std::string(name.text) + "'");
        return *found;
      }

      void readComdatLine()
      {
        const char* at = p;
        Name name = readName();
        need('=', "'='");
        needWord("comdat");
        std::string_view kind = takeWord();
        Comdat::SelectionKind selection = kind == "any"           ? Comdat::Any
                                          : kind == "exactmatch"    ? Comdat::ExactMatch
                                          : kind == "largest"       ? Comdat::Largest
                                          : kind == "nodeduplicate" ? Comdat::NoDeduplicate
                                          : kind == "samesize"      ? Comdat::SameSize
                                                                    : Comdat::SelectionKind(255);
        if (selection == Comdat::SelectionKind(255))
          fail(at, "an unknown comdat kind");
        comdat(name.text, name.hash)->selection = selection;
      }

      // `@name = ...`: a global variable or an alias, its initializer or aliasee left for the second pass.
      void readNamedGlobal()
      {
        const char* at = p;
        Name name = readName();
        need('=', "'=' after a global's name");
        Linkage linkage = readLinkage();
        GlobalValue::ThreadLocalMode threadLocal = readThreadLocal();
        GlobalValue::UnnamedAddr unnamed = readUnnamedAddr();
        if (peekWord() == "addrspace")
          fail(p, "an address space other than 0");
        bool externallyInitialized = eatWord("externally_initialized");
        std::string_view kind = takeWord();
        if (kind == "alias")
        {
          Type* valueType = readType();
          need(',', "',' after an alias's type");
          auto* alias = arena.make<GlobalAlias>(ptrTy, valueType, name.text);
          alias->parent = &module;
          applyLinkage(*alias, linkage);
          alias->threadLocal = threadLocal;
          alias->unnamedAddr = unnamed;
          alias->index = uint32_t(module.aliases.size());
          module.aliases.push_back(alias);
          defineGlobal(name, alias, at);
          deferredGlobals.push_back({alias, p, true, part});
          skipLine();
          alias->line = lineFrom(at);
          alias->textBase = base;
          return;
        }
        if (kind != "global" && kind != "constant")
          fail(at, "expected 'global', 'constant' or 'alias'");
        Type* valueType = readType();
        auto* variable = arena.make<GlobalVariable>(ptrTy, valueType, name.text);
        variable->parent = &module;
        applyLinkage(*variable, linkage);
        variable->threadLocal = threadLocal;
        variable->unnamedAddr = unnamed;
        variable->constant = kind == "constant";
        variable->externallyInitialized = externallyInitialized;
        variable->index = uint32_t(module.globalVariables.size());
        module.globalVariables.push_back(variable);
        defineGlobal(name, variable, at);
        bool hasInitializer =
          !(linkage.hasLinkage && (linkage.linkage == GlobalValue::ExternalLinkage || linkage.linkage == GlobalValue::ExternalWeakLinkage));
        deferredGlobals.push_back({variable, p, hasInitializer, part});
        skipLine();
        variable->line = lineFrom(at);
        variable->textBase = base;
      }

      // The line that starts at `at`, after it has been read (p after its end).
      std::string_view lineFrom(const char* at)
      {
        const char* lineEnd = p;
        while (lineEnd > at && (lineEnd[-1] == '\n' || lineEnd[-1] == '\r'))
          lineEnd--;
        return std::string_view(at, size_t(lineEnd - at));
      }

      void skipLine()
      {
        const char* newline = static_cast<const char*>(memchr(p, '\n', size_t(end - p)));
        p = newline ? newline + 1 : end;
      }

      // The second pass over a global's line: its initializer or aliasee, then its section, comdat, alignment and
      // attachments.
      void readDeferred(const Deferred& deferred)
      {
        p = deferred.at;
        if (auto* alias = llvm::dyn_cast<GlobalAlias>(deferred.value))
        {
          // (an aliasee that is a constant expression may leave out its type, as LLVM's reader allows: codegen's MSVC
          // table names on Windows are `alias i8, getelementptr inbounds (...)`, Layout.cpp)
          std::string_view word = peekWord();
          bool typed = word != "getelementptr" && word != "bitcast" && word != "addrspacecast" && word != "inttoptr";
          if (typed && readType() != ptrTy)
            fail(p, "an alias's aliasee of a type other than ptr");
          alias->aliasee = readConstant(ptrTy);
          endOfLine();
          return;
        }
        auto* variable = static_cast<GlobalVariable*>(deferred.value);
        if (deferred.initializer)
        {
          skip();
          const char* from = p;
          variable->initializer = readConstant(variable->valueType);
          variable->initializerText = std::string_view(from, size_t(p - from));
        }
        std::vector<uint32_t> attachments;
        while (eat(','))
        {
          skip();
          if (*p == '!')
          {
            std::string_view kind = readMetadataName();
            uint32_t node = readMetadataReference(kind == "dbg");
            if (kind == "dbg" && node != NONE)
              attachments.push_back(node);
            continue;
          }
          std::string_view word = takeWord();
          if (word == "section")
            variable->section = readString();
          else if (word == "comdat")
          {
            p -= word.size();
            variable->comdat = readOptionalComdat(*variable);
          }
          else if (word == "align")
          {
            uint64_t align = readUnsigned();
            if (align == 0 || (align & (align - 1)))
              fail(p, "an alignment that is not a power of two");
            variable->alignment = llvm::Align(align);
          }
          else if (word == "partition" || word == "code_model")
            readString();
          else if (word == "no_sanitize_address" || word == "no_sanitize_hwaddress" || word == "sanitize_memtag" ||
                   word == "sanitize_address_dyninit")
          {
          }
          else
            fail(p, "a global's attribute that kir does not read: '" + std::string(word) + "'");
        }
        if (!attachments.empty())
        {
          variable->debugExpressionCount = unsigned(attachments.size());
          variable->debugExpressions = arena.array<uint32_t>(attachments.size());
          std::copy(attachments.begin(), attachments.end(), variable->debugExpressions);
        }
        endOfLine();
      }

      void endOfLine()
      {
        while (*p == ' ' || *p == '\t' || *p == '\r')
          p++;
        if (*p == ';')
          while (p != end && *p != '\n')
            p++;
        if (p != end && *p != '\n')
          fail(p, "expected the end of the line");
      }

      // Functions' headers (define and declare).

      // The attributes the driver gives each function defined (fromPieces), read once, added to set as reading them after
      // its own would: their kinds joined, their numbers and type in place of its own.
      void addDefinedAttributes(AttributeSet& set)
      {
        if (!definedRead)
        {
          const char* at = p;
          const char* atEnd = end;
          p = definedAttributes.data();
          end = p + definedAttributes.size();
          readAttributes(definedSet, true);
          skip();
          if (p != end)
            fail(p, "an attribute the driver gives definitions that kir does not read");
          p = at;
          end = atEnd;
          definedRead = true;
        }
        set.kinds |= definedSet.kinds;
        if (definedSet.byValType)
          set.byValType = definedSet.byValType;
        if (definedSet.alignment)
          set.alignment = definedSet.alignment;
        if (definedSet.stackAlignment)
          set.stackAlignment = definedSet.stackAlignment;
        if (definedSet.dereferenceable)
          set.dereferenceable = definedSet.dereferenceable;
      }

      // The `}` that begins a line and ends the body that p is in.
      const char* closeOfBody(const char* lineStart)
      {
        for (const char* close = p;;)
        {
          const char* newline = static_cast<const char*>(memchr(close, '\n', size_t(end - close)));
          if (!newline)
            fail(lineStart, "end of file in a function's body");
          close = newline + 1;
          if (*close == '}')
            return close;
        }
      }

      void readFunctionHeader(const char* lineStart, bool isDefine)
      {
        Linkage linkage = readLinkage();
        CallingConv::ID convention = readCallingConvention();
        AttributeSets sets;
        readAttributes(sets.result, false);
        Type* resultType = readType();
        skip();
        if (*p != '@')
          fail(p, "expected a function's name");
        const char* nameAt = p;
        Name name = readName();
        // Its parameters.
        need('(', "'(' before a function's parameters");
        std::vector<Type*> parameterTypes;
        std::vector<std::string_view> parameterNames;
        bool varArg = false;
        if (!eat(')'))
        {
          do
          {
            skip();
            if (p[0] == '.' && p[1] == '.' && p[2] == '.')
            {
              p += 3;
              varArg = true;
              break;
            }
            Type* type = readType();
            AttributeSet set;
            readAttributes(set, false);
            sets.parameters.push_back(set);
            parameterTypes.push_back(type);
            skip();
            if (*p == '%')
              parameterNames.push_back(readName().text);
            else
              parameterNames.push_back({});
          } while (eat(','));
          need(')', "')' after a function's parameters");
        }
        const char* afterParameters = p;
        auto* type = static_cast<FunctionType*>(types.functionType(resultType, parameterTypes, varArg));
        auto* function = arena.make<Function>(ptrTy, type, name.text);
        function->parent = &module;
        applyLinkage(*function, linkage);
        function->callingConv = convention;
        function->unnamedAddr = readUnnamedAddr();
        if (peekWord() == "addrspace")
          fail(p, "an address space other than 0");
        readAttributes(sets.function, true);
        if (isDefine && !definedAttributes.empty())
          addDefinedAttributes(sets.function);
        for (;;)
        {
          std::string_view word = peekWord();
          if (word == "section")
          {
            takeWord();
            function->section = readString();
          }
          else if (word == "comdat")
            function->comdat = readOptionalComdat(*function);
          else if (word == "align")
          {
            takeWord();
            function->alignment = llvm::Align(readUnsigned());
          }
          else if (word == "personality")
          {
            takeWord();
            if (readType() != ptrTy)
              fail(p, "a personality of a type other than ptr");
            skip();
            if (*p != '@')
              fail(p, "a personality other than a function");
            const char* personalityAt = p;
            personalities.push_back({function, readName(), personalityAt});
          }
          else if (word == "gc" || word == "prefix" || word == "prologue" || word == "partition")
            fail(p, "a function's '" + std::string(word) + "', which kir does not read");
          else
            break;
        }
        // Attachments: !dbg (a definition's subprogram).
        while (peek() == '!')
        {
          std::string_view kind = readMetadataName();
          uint32_t node = readMetadataReference();
          if (kind == "dbg")
            function->debug = node;
        }
        function->attributes = makeList(sets);
        function->argCount = unsigned(parameterTypes.size());
        if (function->argCount)
        {
          function->args = static_cast<Argument*>(arena.allocate(sizeof(Argument) * function->argCount, alignof(Argument)));
          for (unsigned i = 0; i < function->argCount; ++i)
          {
            Argument* argument = new (function->args + i) Argument(parameterTypes[i], function, i);
            argument->name = parameterNames[i];
          }
        }
        function->intrinsic = Intrinsic::lookup(name.text);
        function->index = uint32_t(module.functions.size());
        module.functions.push_back(function);
        functionParts.push_back(part);
        function->textBase = base;
        defineGlobal(name, function, nameAt);
        function->afterParameters = uint32_t(afterParameters - lineStart);
        if (!isDefine)
        {
          endOfLine();
          function->line = std::string_view(lineStart, size_t(p - lineStart));
          return;
        }
        function->defined = true;
        skip();
        function->line = std::string_view(lineStart, size_t(p - lineStart));
        // Its body: `{` to the `}` that begins a line, which a definition's text knows of its first one.
        need('{', "'{' before a function's body");
        const char* bodyStart = p - 1;
        const char* close = parts[part].firstClose;
        if (!close || close < p)
          close = closeOfBody(lineStart);
        p = close + 1;
        function->body = std::string_view(bodyStart, size_t(p - bodyStart));
      }

      // Metadata: numbered nodes kept as their text; named lists of numbers.

      std::string_view readMetadataName()
      {
        skip();
        if (*p != '!')
          fail(p, "expected '!'");
        const char* from = ++p;
        while (isNameChar(*p) || *p == '\\')
          p++;
        return std::string_view(from, size_t(p - from));
      }

      // A node's number: a definition's own id (pieces::ownIdAt) numbered from its piece's base, a placeholder (`!T`, `!G`)
      // its node's (the pieces' tables). dropAbsent: a global's `, !dbg` placeholder none describes is NONE, the attachment
      // none, as the module's text blanks it out (pieces::resolve).
      uint32_t readMetadataReference(bool dropAbsent = false)
      {
        skip();
        const char* at = p;
        if (*p == '!' && placeholders && (p[1] == 'T' || p[1] == 'G'))
          if (std::optional<uint64_t> key = pieces::placeholderAt(start, size_t(end - start), size_t(p - start), p[1]))
          {
            bool global = p[1] == 'G';
            uint32_t id = pieces::idIn(global ? placeholders->globals : placeholders->types, *key);
            p += 18;
            if (id)
              return id;
            if (global && dropAbsent && at - start >= 7 && memcmp(at - 7, ", !dbg ", 7) == 0)
              return NONE;
            fail(at, global ? "a debug global's placeholder that names none" : "a debug type's placeholder that names none");
          }
        if (*p != '!' || !isDigit(p[1]))
          fail(p, "expected a metadata node's number");
        p++;
        uint64_t number = readUnsigned();
        if (number >= UINT32_MAX)
          fail(p, "a metadata node's number too large");
        uint32_t local = 0;
        if (base && pieces::ownIdAt(at, start, end, local))
          number += base;
        return uint32_t(number);
      }

      void readMetadataLine()
      {
        if (isDigit(p[1]))
        {
          // !N = [distinct] !...
          const char* at = p;
          p++;
          uint64_t number = readUnsigned();
          uint32_t local = 0;
          if (base && pieces::ownIdAt(at, start, end, local))
            number += base;
          need('=', "'=' after a metadata node's number");
          skip();
          const char* from = p;
          const char* newline = static_cast<const char*>(memchr(p, '\n', size_t(end - p)));
          const char* to = newline ? newline : end;
          if (number >= module.metadata.size())
            module.metadata.resize(std::max<size_t>(number + 1, module.metadata.size() * 2));
          if (module.metadata[number].at)
            fail(from, "redefinition of metadata node !" + std::to_string(number));
          module.metadata[number].at = from;
          module.metadata[number].length = uint32_t(to - from);
          module.metadata[number].base = base;
          p = to;
          return;
        }
        // !name = !{!1, !2}
        std::string_view name = readMetadataName();
        need('=', "'=' after named metadata");
        need('!', "'!{'");
        need('{', "'!{'");
        std::vector<uint32_t> list;
        if (!eat('}'))
        {
          do
            list.push_back(readMetadataReference());
          while (eat(','));
          need('}', "'}' after named metadata");
        }
        module.namedMetadata.emplace_back(name, std::move(list));
      }

      void readNamedType()
      {
        const char* at = p;
        Name name = readName();
        need('=', "'=' after a type's name");
        needWord("type");
        bool made = false;
        StructType*& entry = namedTypes.insert(name.text, name.hash, made);
        if (made)
          entry = types.namedStruct(name.text);
        // (Taken out of the table: the body's types may add entries to it, which moves them. Until 2026-12-23 `entry` was read
        // again after the body, in the table's old memory, which was freed when the body had made the table grow.)
        StructType* const type = entry;
        if (!type->opaque || type->count)
          fail(at, "redefinition of type '%" + std::string(name.text) + "'");
        if (eatWord("opaque"))
        {
          module.typeLines.push_back(std::string_view(at, size_t(p - at)));
          return;
        }
        bool packed = false;
        if (eat('<'))
        {
          need('{', "'{' after '<'");
          packed = true;
        }
        else
          need('{', "'{' in a struct type's definition");
        std::vector<Type*> elements = readStructBody();
        if (packed)
          need('>', "'>' after a packed struct");
        types.setBody(type, elements, packed);
        definedTypes.push_back(type);
        module.typeLines.push_back(std::string_view(at, size_t(p - at)));
      }

      void readDeclarations()
      {
        for (;;)
        {
          skipLines();
          if (p >= end)
            break;
          switch (*p)
          {
            case '%': readNamedType(); break;
            case '@': readNamedGlobal(); break;
            case '$': readComdatLine(); break;
            case '!': readMetadataLine(); break;
            case 'a': readAttributeGroup(); break;
            default:
            {
              const char* lineStart = p;
              std::string_view word = takeWord();
              if (word == "define")
                readFunctionHeader(lineStart, true);
              else if (word == "declare")
                readFunctionHeader(lineStart, false);
              else if (word == "target")
              {
                std::string_view what = takeWord();
                need('=', "'='");
                std::string_view value = readString();
                if (what == "triple")
                  module.triple = value;
                else if (what == "datalayout")
                {
                  if (value == DataLayout::windowsText)
                    module.layout.coffNames = true;
                  else if (value != DataLayout::elfText)
                    fail(p, "a data layout other than x86-64's");
                }
                else
                  fail(p, "expected 'triple' or 'datalayout'");
              }
              else if (word == "source_filename")
              {
                need('=', "'='");
                module.sourceFileName = readString();
              }
              else if (word == "module")
              {
                needWord("asm");
                std::string_view line = readString();
                moduleAsm += line;
                moduleAsm += '\n';
              }
              else
                fail(p, "a top-level entity kir does not read: '" + std::string(word) + "'");
            }
          }
        }
        // (every type a body names has its body: an opaque struct is a declared, never defined, type)
        if (!moduleAsm.empty())
          module.moduleAsm = arena.copy(moduleAsm);
      }

      // Constants.

      Constant* smallInteger(Type* type, int64_t value)
      {
        // (the integers kpp's text names most, made once: -1 to 64 of i1, i8, i16, i32, i64)
        int slot = -1;
        switch (type->bits)
        {
          case 1: slot = 0; break;
          case 8: slot = 1; break;
          case 16: slot = 2; break;
          case 32: slot = 3; break;
          case 64: slot = 4; break;
          default: break;
        }
        if (slot < 0 || value < -1 || value > 64)
          return nullptr;
        ConstantInt*& cached = smallIntegers[slot][value + 1];
        if (!cached)
          cached = module.constantInt(type, uint64_t(value), true);
        return cached;
      }

      Constant* integer(Type* type, const char* from, const char* to)
      {
        bool negative = *from == '-';
        const char* digits = from + (negative ? 1 : 0);
        unsigned width = type->bits;
        if (to - digits <= 18)
        {
          uint64_t magnitude = 0;
          for (const char* d = digits; d != to; d++)
            magnitude = magnitude * 10 + unsigned(*d - '0');
          if (magnitude <= 64 || (negative && magnitude == 1))
          {
            int64_t value = negative ? -int64_t(magnitude) : int64_t(magnitude);
            if (Constant* cached = smallInteger(type, value))
              return cached;
          }
          uint64_t value = negative ? uint64_t(0) - magnitude : magnitude;
          if (width > 64)
            return module.constantInt(type, llvm::APInt(width, value, negative));
          return module.constantInt(type, llvm::APInt(width, width < 64 ? value & ((uint64_t(1) << width) - 1) : value));
        }
        // (LLVM's APSInt of the text, extended or truncated to the type's width)
        unsigned bits = unsigned(to - digits) * 4 + 2;
        llvm::APInt value(bits, llvm::StringRef(from, size_t(to - from)), 10);
        return module.constantInt(type, value.sextOrTrunc(width));
      }

      const llvm::fltSemantics& semanticsOf(Type* type, const char* at)
      {
        switch (type->id)
        {
          case Type::HalfTyID: return llvm::APFloat::IEEEhalf();
          case Type::BFloatTyID: return llvm::APFloat::BFloat();
          case Type::FloatTyID: return llvm::APFloat::IEEEsingle();
          case Type::DoubleTyID: return llvm::APFloat::IEEEdouble();
          case Type::X86_FP80TyID: return llvm::APFloat::x87DoubleExtended();
          case Type::FP128TyID: return llvm::APFloat::IEEEquad();
          default: fail(at, "a floating-point constant of type " + type->text());
        }
      }

      Constant* floating(Type* type, const char* from, const char* to)
      {
        const llvm::fltSemantics& semantics = semanticsOf(type, from);
        llvm::APFloat value(0.0);
        if (from[0] == '0' && from[1] == 'x')
        {
          const char* digits = from + 2;
          char kind = 'J';
          if ((*digits >= 'K' && *digits <= 'M') || *digits == 'H' || *digits == 'R')
            kind = *digits++;
          size_t count = size_t(to - digits);
          if (kind == 'K' || kind == 'L')
          {
            // (x87's 80 bits: 20 digits; IEEE quad's 128: 32 digits, the high 64 bits last in LLVM's text)
            llvm::APInt bits(kind == 'K' ? 80 : 128, llvm::StringRef(digits, count), 16);
            if (kind == 'L')
            {
              // LLVM writes fp128 as its low 64 bits, then its high 64 bits.
              llvm::APInt low = bits.lshr(64).trunc(64);
              llvm::APInt high = bits.trunc(64);
              bits = (high.zext(128) << 64) | low.zext(128);
            }
            value = llvm::APFloat(kind == 'K' ? llvm::APFloat::x87DoubleExtended() : llvm::APFloat::IEEEquad(), bits);
          }
          else if (kind == 'M')
            fail(from, "a PowerPC double double constant");
          else
          {
            uint64_t bits = 0;
            for (const char* d = digits; d != to; d++)
              bits = bits * 16 + hexValue(*d);
            if (kind == 'H')
              value = llvm::APFloat(llvm::APFloat::IEEEhalf(), llvm::APInt(16, bits));
            else if (kind == 'R')
              value = llvm::APFloat(llvm::APFloat::BFloat(), llvm::APInt(16, bits));
            else
              value = llvm::APFloat(llvm::APFloat::IEEEdouble(), llvm::APInt(64, bits));
          }
        }
        else
          value = llvm::APFloat(llvm::APFloat::IEEEdouble(), llvm::StringRef(from, size_t(to - from)));
        if (&value.getSemantics() != &semantics)
        {
          bool losesInfo = false;
          value.convert(semantics, llvm::APFloat::rmNearestTiesToEven, &losesInfo);
        }
        auto* constant = arena.make<ConstantFP>(type, value);
        if (type->id == Type::X86_FP80TyID || type->id == Type::FP128TyID)
          module.destroyed.push_back(constant);
        return constant;
      }

      // The end of the number at p, and whether it is a floating-point one.
      const char* scanNumber(bool& isFloat)
      {
        const char* q = p;
        if (p[0] == '0' && p[1] == 'x')
        {
          q = p + 2;
          if ((*q >= 'K' && *q <= 'M') || *q == 'H' || *q == 'R')
            q++;
          while (isHexDigit(*q))
            q++;
          isFloat = true;
          return q;
        }
        if (*q == '-' || *q == '+')
          q++;
        while (isDigit(*q))
          q++;
        isFloat = false;
        if (*q == '.')
        {
          isFloat = true;
          q++;
          while (isDigit(*q))
            q++;
          if ((*q == 'e' || *q == 'E') && (isDigit(q[1]) || ((q[1] == '-' || q[1] == '+') && isDigit(q[2]))))
          {
            q += 2;
            while (isDigit(*q))
              q++;
          }
        }
        return q;
      }

      Constant* data(Type* type, const char* bytes, size_t size) { return module.data(type, bytes, size); }
      Constant* aggregate(Type* type, std::vector<Constant*>& elements) { return module.aggregate(type, elements); }

      Constant** copyConstants(const std::vector<Constant*>& elements)
      {
        Constant** list = arena.array<Constant*>(elements.size());
        std::copy(elements.begin(), elements.end(), list);
        return list;
      }

      // A constant expression after its keyword (getelementptr, ptrtoint, ...), folded as LLVM's ConstantExpr::get folds
      // it: a GEP whose indices are all zero is its pointer, a cast of null or undef is the type's null or undef.
      Constant* constantExpression(std::string_view word, Type* type, const char* at)
      {
        unsigned opcode = 0;
        if (word == "getelementptr")
        {
          bool inBounds = eatWord("inbounds");
          need('(', "'(' after getelementptr");
          Type* source = readType();
          need(',', "',' after a GEP's type");
          std::vector<Constant*> operands;
          do
          {
            Type* operandType = readType();
            operands.push_back(readConstant(operandType));
          } while (eat(','));
          need(')', "')' after a GEP's operands");
          if (operands[0]->type != ptrTy)
            fail(at, "a GEP of a value of a type other than ptr");
          if (type != ptrTy)
            fail(at, "a GEP where a value of type " + type->text() + " is expected");
          checkIndices(source, operands, at);
          if (llvm::isa<PoisonValue>(operands[0]))
            return module.poison(ptrTy);
          if (llvm::isa<UndefValue>(operands[0]))
            return module.undef(ptrTy);
          bool noOp = true;
          for (size_t i = 1; i < operands.size(); ++i)
            noOp = noOp && (operands[i]->isNullValue() || llvm::isa<UndefValue>(operands[i]));
          if (noOp)
            return operands[0];
          auto* expression =
            arena.make<ConstantExpr>(ptrTy, Instruction::GetElementPtr, copyConstants(operands), unsigned(operands.size()));
          expression->sourceElementType = source;
          expression->inBounds = inBounds;
          return expression;
        }
        if (word == "ptrtoint")
          opcode = Instruction::PtrToInt;
        else if (word == "inttoptr")
          opcode = Instruction::IntToPtr;
        else if (word == "bitcast")
          opcode = Instruction::BitCast;
        else if (word == "trunc")
          opcode = Instruction::Trunc;
        else if (word == "addrspacecast")
          fail(at, "an addrspacecast");
        if (opcode)
        {
          need('(', "'(' after a cast");
          Type* sourceType = readType();
          Constant* operand = readConstant(sourceType);
          needWord("to");
          Type* destination = readType();
          need(')', "')' after a cast");
          if (destination != type)
            fail(at, "a cast to " + destination->text() + " where a value of type " + type->text() + " is expected");
          checkCast(opcode, sourceType, destination, at);
          if (llvm::isa<PoisonValue>(operand))
            return module.poison(destination);
          if (llvm::isa<UndefValue>(operand))
            return module.undef(destination);
          if (operand->isNullValue())
            return module.nullValue(destination);
          if (opcode == Instruction::Trunc && operand->kind == Value::ConstantIntVal)
            return module.constantInt(destination, static_cast<ConstantInt*>(operand)->value.trunc(destination->bits));
          if (opcode == Instruction::BitCast && sourceType == destination)
            return operand;
          Constant** list = arena.array<Constant*>(1);
          list[0] = operand;
          return arena.make<ConstantExpr>(destination, opcode, list, 1);
        }
        if (word == "add" || word == "sub" || word == "mul" || word == "xor" || word == "shl")
        {
          opcode = word == "add" ? Instruction::Add : word == "sub" ? Instruction::Sub : word == "mul" ? Instruction::Mul
                                                   : word == "xor" ? Instruction::Xor : Instruction::Shl;
          while (eatWord("nuw") || eatWord("nsw"))
          {
          }
          need('(', "'('");
          Type* leftType = readType();
          Constant* left = readConstant(leftType);
          need(',', "','");
          Type* rightType = readType();
          Constant* right = readConstant(rightType);
          need(')', "')'");
          if (leftType != type || rightType != type || !type->isIntegerTy())
            fail(at, "a binary constant expression's operands of another type than its own");
          if (left->kind == Value::ConstantIntVal && right->kind == Value::ConstantIntVal)
          {
            const llvm::APInt& a = static_cast<ConstantInt*>(left)->value;
            const llvm::APInt& b = static_cast<ConstantInt*>(right)->value;
            switch (opcode)
            {
              case Instruction::Add: return module.constantInt(type, a + b);
              case Instruction::Sub: return module.constantInt(type, a - b);
              case Instruction::Mul: return module.constantInt(type, a * b);
              case Instruction::Xor: return module.constantInt(type, a ^ b);
              default: break;
            }
          }
          Constant** list = arena.array<Constant*>(2);
          list[0] = left;
          list[1] = right;
          return arena.make<ConstantExpr>(type, opcode, list, 2);
        }
        fail(at, "a constant expression kir does not read: '" + std::string(word) + "'");
      }

      // A GEP's indices: struct indices are i32 constants in range; any other index an integer.
      void checkIndices(Type* source, const std::vector<Constant*>& operands, const char* at)
      {
        Type* indexed = source;
        for (size_t i = 1; i < operands.size(); ++i)
        {
          Type* indexType = operands[i]->type;
          if (!indexType->isIntegerTy())
            fail(at, "a GEP index of a type other than an integer");
          if (i == 1)
            continue;
          if (indexed->id == Type::StructTyID)
          {
            auto* index = llvm::dyn_cast<ConstantInt>(operands[i]);
            if (!index || index->value.getZExtValue() >= indexed->count)
              fail(at, "a GEP's struct index out of range");
            indexed = indexed->contained[index->value.getZExtValue()];
          }
          else if (indexed->id == Type::ArrayTyID || indexed->id == Type::FixedVectorTyID)
            indexed = indexed->element;
          else
            fail(at, "a GEP indexing into a type that is not an aggregate");
        }
      }

      // A cast's types are the cast's.
      void checkCast(unsigned opcode, Type* from, Type* to, const char* at)
      {
        bool valid = false;
        unsigned fromBits = from->getScalarSizeInBits(), toBits = to->getScalarSizeInBits();
        bool vectors = from->isVectorTy() == to->isVectorTy() && (!from->isVectorTy() || from->elements == to->elements);
        switch (opcode)
        {
          case Instruction::Trunc: valid = vectors && from->isIntOrIntVectorTy() && to->isIntOrIntVectorTy() && fromBits > toBits; break;
          case Instruction::ZExt:
          case Instruction::SExt: valid = vectors && from->isIntOrIntVectorTy() && to->isIntOrIntVectorTy() && fromBits < toBits; break;
          case Instruction::FPTrunc: valid = vectors && from->isFPOrFPVectorTy() && to->isFPOrFPVectorTy() && fromBits > toBits; break;
          case Instruction::FPExt: valid = vectors && from->isFPOrFPVectorTy() && to->isFPOrFPVectorTy() && fromBits < toBits; break;
          case Instruction::FPToUI:
          case Instruction::FPToSI: valid = vectors && from->isFPOrFPVectorTy() && to->isIntOrIntVectorTy(); break;
          case Instruction::UIToFP:
          case Instruction::SIToFP: valid = vectors && from->isIntOrIntVectorTy() && to->isFPOrFPVectorTy(); break;
          case Instruction::PtrToInt: valid = vectors && from->isPtrOrPtrVectorTy() && to->isIntOrIntVectorTy(); break;
          case Instruction::IntToPtr: valid = vectors && from->isIntOrIntVectorTy() && to->isPtrOrPtrVectorTy(); break;
          case Instruction::BitCast:
          {
            if (!from->laidOut)
              DataLayout::layOut(from);
            if (!to->laidOut)
              DataLayout::layOut(to);
            valid = from->isFirstClassType() && to->isFirstClassType() && !from->isAggregateType() && !to->isAggregateType() &&
                    from->isPtrOrPtrVectorTy() == to->isPtrOrPtrVectorTy() && from->sizeInBits == to->sizeInBits;
            break;
          }
          default: break;
        }
        if (!valid)
          fail(at, std::string("invalid cast opcode for cast from '") + from->text() + "' to '" + to->text() + "'");
      }

      // A constant of `type` at p (a global's initializer, a constant operand).
      Constant* readConstant(Type* type)
      {
        Value* value = readValue(type, nullptr);
        if (value->kind > Value::ConstantTokenNoneVal)
          fail(p, "expected a constant");
        return static_cast<Constant*>(value);
      }

      // A value of `type` at p: a local (in a body: `function` is its function), a global or a constant.
      Value* readValue(Type* type, Function* function)
      {
        skip();
        const char* at = p;
        char c = *p;
        if (c == '%')
        {
          if (!function)
            fail(at, "a local value outside a function's body");
          Name name = readName();
          bool made = false;
          Local& local = locals.insert(name.text, name.hash, made);
          if (local.value)
          {
            if (local.value->type != type)
              fail(at, "'%" + std::string(name.text) + "' defined with type '" + local.value->type->text() + "' but expected '" +
                         type->text() + "'");
            return local.value;
          }
          if (local.block)
            fail(at, "'%" + std::string(name.text) + "' is a block, used as a value");
          if (!local.forward)
          {
            local.forward = arena.make<Forward>(type);
            local.forward->at = at;
            forwards++;
          }
          else if (local.forward->type != type)
            fail(at, "'%" + std::string(name.text) + "' used with two types");
          return local.forward;
        }
        if (c == '@')
        {
          Name name = readName();
          if (type != ptrTy)
            fail(at, "a global's address where a value of type " + type->text() + " is expected");
          return global(name, at);
        }
        // `u0x...`, `s0x...`: an integer in hexadecimal, as LLVM's lexer reads it (the digits' APSInt, unsigned or signed,
        // then extended or truncated to the type's width)
        if ((c == 'u' || c == 's') && p[1] == '0' && p[2] == 'x' && isHexDigit(p[3]))
        {
          if (type->id != Type::IntegerTyID)
            fail(at, "an integer constant where a value of type " + type->text() + " is expected");
          const char* digits = p + 3;
          const char* to = digits;
          while (isHexDigit(*to))
            to++;
          p = to;
          if (isNameChar(*p))
            fail(at, "a malformed number");
          llvm::APInt value(unsigned(to - digits) * 4, llvm::StringRef(digits, size_t(to - digits)), 16);
          unsigned active = value.getActiveBits();
          if (active > 0 && active < value.getBitWidth())
            value = value.trunc(active);
          return module.constantInt(type, c == 'u' ? value.zextOrTrunc(type->bits) : value.sextOrTrunc(type->bits));
        }
        if (isDigit(c) || ((c == '-' || c == '+') && isDigit(p[1])))
        {
          bool isFloat = false;
          const char* to = scanNumber(isFloat);
          const char* from = p;
          p = to;
          if (isNameChar(*p) && !(isFloat && from[1] == 'x'))
            fail(at, "a malformed number");
          if (type->id == Type::IntegerTyID)
          {
            if (isFloat)
              fail(at, "a floating-point constant where an integer is expected");
            return integer(type, from, to);
          }
          if (type->isFloatingPointTy())
            return floating(type, from, to);
          fail(at, "a number where a value of type " + type->text() + " is expected");
        }
        switch (c)
        {
          case '[':
          {
            p++;
            if (type->id != Type::ArrayTyID)
              fail(at, "an array constant where a value of type " + type->text() + " is expected");
            std::vector<Constant*> elements;
            if (!eat(']'))
            {
              do
              {
                Type* elementType = readType();
                if (elementType != type->element)
                  fail(p, "an array element of another type than the array's");
                elements.push_back(readConstant(elementType));
              } while (eat(','));
              need(']', "']' after an array constant");
            }
            if (elements.size() != type->elements)
              fail(at, "an array constant with another number of elements than its type");
            return aggregate(type, elements);
          }
          case '{':
          {
            p++;
            return readStructConstant(type, false, at);
          }
          case '<':
          {
            p++;
            if (*p == '{')
            {
              p++;
              Constant* constant = readStructConstant(type, true, at);
              need('>', "'>' after a packed struct constant");
              return constant;
            }
            if (!type->isVectorTy())
              fail(at, "a vector constant where a value of type " + type->text() + " is expected");
            std::vector<Constant*> elements;
            do
            {
              Type* elementType = readType();
              if (elementType != type->element)
                fail(p, "a vector element of another type than the vector's");
              elements.push_back(readConstant(elementType));
            } while (eat(','));
            need('>', "'>' after a vector constant");
            if (elements.size() != type->elements)
              fail(at, "a vector constant with another number of elements than its type");
            return aggregate(type, elements);
          }
          case 'c':
            if (p[1] == '"')
            {
              p++;
              std::string_view bytes = readString();
              if (type->id != Type::ArrayTyID || type->element != i8 || type->elements != bytes.size())
                fail(at, "a string constant of another type than its own");
              return data(type, bytes.data(), bytes.size());
            }
            break;
          default: break;
        }
        std::string_view word = takeWord();
        if (word.empty())
          fail(at, "expected a value");
        switch (word[0])
        {
          case 'f':
            if (word == "false")
            {
              if (type != i1)
                fail(at, "'false' where a value of type " + type->text() + " is expected");
              return smallInteger(i1, 0);
            }
            break;
          case 't':
            if (word == "true")
            {
              if (type != i1)
                fail(at, "'true' where a value of type " + type->text() + " is expected");
              return smallInteger(i1, 1);
            }
            if (word == "trunc")
              return constantExpression(word, type, at);
            break;
          case 'n':
            if (word == "null")
            {
              if (type != ptrTy)
                fail(at, "'null' where a value of type " + type->text() + " is expected");
              return module.nullValue(ptrTy);
            }
            if (word == "none")
            {
              if (type->id != Type::TokenTyID)
                fail(at, "'none' where a value of type " + type->text() + " is expected");
              return module.nullValue(type);
            }
            break;
          case 'u':
            if (word == "undef")
              return module.undef(type);
            break;
          case 'p':
            if (word == "poison")
              return module.poison(type);
            if (word == "ptrtoint")
              return constantExpression(word, type, at);
            break;
          case 'z':
            if (word == "zeroinitializer")
            {
              if (type->isVoidTy() || type->id == Type::LabelTyID || type->id == Type::MetadataTyID || type->isFunctionTy())
                fail(at, "'zeroinitializer' of type " + type->text());
              return module.nullValue(type);
            }
            break;
          default: break;
        }
        return constantExpression(word, type, at);
      }

      Constant* readStructConstant(Type* type, bool packed, const char* at)
      {
        if (type->id != Type::StructTyID || type->packed != packed)
          fail(at, "a struct constant where a value of type " + type->text() + " is expected");
        std::vector<Constant*> elements;
        if (!eat('}'))
        {
          do
          {
            Type* elementType = readType();
            if (elements.size() >= type->count || elementType != type->contained[elements.size()])
              fail(p, "a struct constant's element of another type than its struct's");
            elements.push_back(readConstant(elementType));
          } while (eat(','));
          need('}', "'}' after a struct constant");
        }
        if (elements.size() != type->count)
          fail(at, "a struct constant with another number of elements than its type");
        return aggregate(type, elements);
      }

      // Functions' bodies.

      BasicBlock* block(const Name& name, const char* at)
      {
        bool made = false;
        Local& local = locals.insert(name.text, name.hash, made);
        if (local.value || local.forward)
          fail(at, "'%" + std::string(name.text) + "' is a value, used as a block");
        if (!local.block)
        {
          local.block = arena.make<BasicBlock>();
          local.block->parent = currentFunction;
          local.block->label = name.text;
          undefinedBlocks++;
        }
        return local.block;
      }

      BasicBlock* readBlockReference()
      {
        if (readType() != types.labelType())
          fail(p, "expected 'label'");
        skip();
        if (*p != '%')
          fail(p, "expected a block's name");
        const char* at = p;
        return block(readName(), at);
      }

      void defineValue(const Name& name, Value* value, const char* at)
      {
        bool made = false;
        Local& local = locals.insert(name.text, name.hash, made);
        if (local.value || local.block)
          fail(at, "redefinition of '%" + std::string(name.text) + "'");
        local.value = value;
        if (Forward* forward = local.forward)
        {
          if (forward->type != value->type)
            fail(at, "'%" + std::string(name.text) + "' defined with type '" + value->type->text() + "' but expected '" +
                       forward->type->text() + "'");
          for (Patch* patch = forward->patches; patch; patch = patch->next)
          {
            *patch->slot = value;
            noteUse(value, patch->user);
          }
          local.forward = nullptr;
          forwards--;
        }
      }

      static void noteUse(Value* value, Instruction* user)
      {
        if (value->kind == Value::InstructionVal || value->kind == Value::ArgumentVal)
        {
          if (value->uses++ == 0)
            value->firstUser = user;
        }
      }

      // The instruction's operands' uses counted, and a patch for each operand named before its definition.
      void noteUses(Instruction* instruction)
      {
        for (uint32_t i = 0; i < instruction->operandCount; ++i)
        {
          Value* value = instruction->operandList[i];
          if (value->kind == Value::MemoryUseVal)
          {
            auto* forward = static_cast<Forward*>(value);
            forward->patches = arena.make<Patch>(Patch{&instruction->operandList[i], instruction, forward->patches});
          }
          else
            noteUse(value, instruction);
        }
      }

      template<typename T>
      T* make(Type* type, unsigned operands)
      {
        T* instruction = arena.make<T>(type, currentBlock);
        instruction->operandCount = operands;
        instruction->operandList = operands ? arena.array<Value*>(operands) : nullptr;
        return instruction;
      }

      template<typename T>
      T* makeWithOpcode(Type* type, unsigned opcode, unsigned operands)
      {
        T* instruction = arena.make<T>(type, opcode, currentBlock);
        instruction->operandCount = operands;
        instruction->operandList = operands ? arena.array<Value*>(operands) : nullptr;
        return instruction;
      }

      void readBody(Function& function)
      {
        currentFunction = &function;
        locals.clear();
        forwards = 0;
        undefinedBlocks = 0;
        blocks.clear();
        records.clear();
        pendingRecords = 0;
        for (unsigned i = 0; i < function.argCount; ++i)
        {
          Argument& argument = function.args[i];
          if (argument.name.empty())
            continue;
          defineValue(Name{argument.name, NameHash::hash(argument.name.data(), argument.name.size())}, &argument, function.body.data());
        }
        p = function.body.data() + 1; // (after its '{')
        currentBlock = nullptr;
        for (;;)
        {
          skipLines();
          if (*p == '}')
          {
            p++;
            break;
          }
          const char* at = p;
          // A label: `name:` at the line's start.
          if (isNameStart(*p) || isDigit(*p) || *p == '"')
          {
            const char* q = p;
            if (*q == '"')
            {
              const char* close = static_cast<const char*>(memchr(q + 1, '"', size_t(end - q - 1)));
              q = close ? close + 1 : end;
            }
            else
              while (isNameChar(*q))
                q++;
            if (*q == ':')
            {
              Name name;
              if (*p == '"')
              {
                const char* from = p + 1;
                name.text = unescape(std::string_view(from, size_t(q - 1 - from)));
              }
              else
                name.text = std::string_view(p, size_t(q - p));
              name.hash = NameHash::hash(name.text.data(), name.text.size());
              p = q + 1;
              startBlock(name, at);
              continue;
            }
          }
          if (*p == '#')
          {
            readDebugRecord();
            continue;
          }
          if (!currentBlock)
          {
            if (!blocks.empty())
              fail(at, "an instruction after a block's terminator, before a label");
            // (an unnamed entry block)
            currentBlock = arena.make<BasicBlock>();
            currentBlock->parent = &function;
            currentBlock->number = 0;
            blocks.push_back(currentBlock);
          }
          readInstructionLine();
        }
        if (currentBlock)
          fail(p, "a block that does not end in a terminator");
        if (forwards)
        {
          const char* at = nullptr;
          std::string name;
          locals.forEach([&](std::string_view text, Local& local) {
            if (local.forward && !at)
            {
              at = local.forward->at;
              name = std::string(text);
            }
          });
          fail(at, "use of undefined value '%" + name + "'");
        }
        if (undefinedBlocks)
        {
          std::string name;
          locals.forEach([&](std::string_view text, Local& local) {
            if (local.block && !local.blockDefined && name.empty())
              name = std::string(text);
          });
          fail(p, "use of undefined block '%" + name + "'");
        }
        if (pendingRecords)
          fail(p, "a debug record after a block's last instruction");
        function.blockCount = unsigned(blocks.size());
        function.blockList = arena.array<BasicBlock*>(blocks.size());
        std::copy(blocks.begin(), blocks.end(), function.blockList);
        if (!records.empty())
        {
          function.debugRecordCount = unsigned(records.size());
          function.debugRecords = arena.array<DebugRecord>(records.size());
          std::copy(records.begin(), records.end(), function.debugRecords);
        }
        currentFunction = nullptr;
      }

      void startBlock(const Name& name, const char* at)
      {
        if (currentBlock)
          fail(at, "a label inside a block that has no terminator");
        BasicBlock* defined = block(name, at);
        bool made = false;
        Local& local = locals.insert(name.text, name.hash, made);
        if (local.blockDefined)
          fail(at, "redefinition of block '%" + std::string(name.text) + "'");
        local.blockDefined = true;
        undefinedBlocks--;
        defined->number = uint32_t(blocks.size());
        blocks.push_back(defined);
        currentBlock = defined;
      }

      void append(Instruction* instruction)
      {
        BasicBlock* block = currentBlock;
        instruction->parent = block;
        instruction->prev = block->last;
        if (block->last)
          block->last->next = instruction;
        else
          block->first = instruction;
        block->last = instruction;
        // (the debug records read before it are its)
        for (size_t i = records.size() - pendingRecords; i < records.size(); ++i)
          records[i].instruction = instruction;
        pendingRecords = 0;
      }

      // `#dbg_declare(ptr %v, !12, !DIExpression(), !13)` and #dbg_value's.
      void readDebugRecord()
      {
        const char* at = p++;
        std::string_view word = takeWord();
        DebugRecord record;
        if (word == "dbg_declare")
          record.kind = DebugRecord::Declare;
        else if (word == "dbg_value")
          record.kind = DebugRecord::Value;
        else if (word == "dbg_assign")
          fail(at, "a #dbg_assign record");
        else
          fail(at, "an unknown debug record");
        need('(', "'(' after a debug record");
        // Its location: a typed value, or metadata (`!{}`, a poison).
        skip();
        if (*p == '!')
        {
          if (p[1] == '{' && p[2] == '}')
            p += 3;
          else
            fail(p, "a debug record's location kir does not read");
        }
        else
        {
          Type* type = readType();
          Value* value = readValue(type, currentFunction);
          if (value->kind == Value::MemoryUseVal)
            fail(at, "a debug record of a value defined after it");
          record.location = value;
        }
        need(',', "','");
        record.variable = readMetadataReference();
        need(',', "','");
        skip();
        const char* expression = p;
        if (memcmp(p, "!DIExpression(", 14) != 0)
          fail(p, "expected a DIExpression");
        const char* close = static_cast<const char*>(memchr(p, ')', size_t(end - p)));
        if (!close)
          fail(p, "end of file in a DIExpression");
        p = close + 1;
        record.expression = std::string_view(expression, size_t(p - expression));
        need(',', "','");
        record.debugLocation = readMetadataReference();
        need(')', "')' after a debug record");
        records.push_back(record);
        pendingRecords++;
      }

      // `, !dbg !N` (and the like) after an instruction.
      void readAttachments(Instruction* instruction, bool comma)
      {
        for (;;)
        {
          if (!comma)
          {
            skip();
            if (*p != ',')
              return;
            p++;
          }
          comma = false;
          std::string_view kind = readMetadataName();
          // (a streaming store's hint, which TPDE does not take, written in place: `!nontemporal !{i32 1}`)
          skip();
          if (kind == "nontemporal" && p[0] == '!' && p[1] == '{')
          {
            const char* close = static_cast<const char*>(memchr(p, '}', size_t(end - p)));
            if (!close)
              fail(p, "end of file in a metadata tuple");
            p = close + 1;
            continue;
          }
          uint32_t node = readMetadataReference();
          if (kind == "dbg")
            instruction->debugLocation = node;
          else if (kind != "srcloc" && kind != "nonnull" && kind != "range" && kind != "heapallocsite" && kind != "annotation" &&
                   kind != "nontemporal")
            fail(p, "an instruction's attachment kir does not read: !" + std::string(kind));
        }
      }

      // `, align N` after a memory instruction: whether it took the comma of an attachment instead.
      bool readOptionalAlign(llvm::Align& align, bool required)
      {
        skip();
        if (*p != ',')
        {
          if (required)
            fail(p, "expected ', align'");
          return false;
        }
        const char* comma = p++;
        if (eatWord("align"))
        {
          uint64_t value = readUnsigned();
          if (value == 0 || (value & (value - 1)))
            fail(p, "an alignment that is not a power of two");
          align = llvm::Align(value);
          return false;
        }
        if (required)
          fail(p, "expected 'align'");
        p = comma;
        return false;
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
        fail(p, "expected an atomic ordering");
      }

      uint8_t readSyncScope()
      {
        if (!eatWord("syncscope"))
          return 1;
        need('(', "'('");
        std::string_view scope = readString();
        need(')', "')'");
        if (scope == "singlethread")
          return 0;
        fail(p, "a sync scope other than singlethread");
      }

      void readInstructionLine()
      {
        skip();
        const char* at = p;
        Name result;
        bool hasResult = false;
        if (*p == '%')
        {
          result = readName();
          need('=', "'=' after an instruction's name");
          hasResult = true;
        }
        skip();
        const char* keywordAt = p;
        std::string_view word = takeWord();
        if (word.empty())
          fail(keywordAt, "expected an instruction");
        Instruction* instruction = readInstruction(word, keywordAt);
        instruction->at = uint32_t(at - currentFunction->body.data());
        if (hasResult)
        {
          if (instruction->type->isVoidTy())
            fail(at, "naming a value of type void");
          defineValue(result, instruction, at);
        }
        append(instruction);
        if (instruction->isTerminator())
          currentBlock = nullptr;
      }

      Value* operand(Type* type) { return readValue(type, currentFunction); }

      Value* typedOperand()
      {
        Type* type = readType();
        return operand(type);
      }

      Instruction* readInstruction(std::string_view word, const char* at)
      {
        switch (word[0])
        {
          case 'a':
            if (word == "alloca")
              return readAlloca();
            if (word == "add")
              return readBinary(Instruction::Add, at);
            if (word == "and")
              return readBinary(Instruction::And, at);
            if (word == "ashr")
              return readBinary(Instruction::AShr, at);
            if (word == "atomicrmw")
              return readAtomicRMW(at);
            if (word == "addrspacecast")
              return readCast(Instruction::AddrSpaceCast, at);
            break;
          case 'b':
            if (word == "br")
              return readBranch(at);
            if (word == "bitcast")
              return readCast(Instruction::BitCast, at);
            break;
          case 'c':
            if (word == "call")
              return readCall(0, at);
            if (word == "cmpxchg")
              return readCmpXchg(at);
            if (word == "catchswitch")
              return readCatchSwitch();
            if (word == "catchpad")
              return readFuncletPad(Instruction::CatchPad);
            if (word == "cleanuppad")
              return readFuncletPad(Instruction::CleanupPad);
            if (word == "catchret")
              return readCatchReturn();
            if (word == "cleanupret")
              return readCleanupReturn();
            break;
          case 'e':
            if (word == "extractvalue")
              return readExtractValue(at);
            if (word == "extractelement")
              return readExtractElement(at);
            break;
          case 'f':
            if (word == "fadd")
              return readBinary(Instruction::FAdd, at);
            if (word == "fsub")
              return readBinary(Instruction::FSub, at);
            if (word == "fmul")
              return readBinary(Instruction::FMul, at);
            if (word == "fdiv")
              return readBinary(Instruction::FDiv, at);
            if (word == "frem")
              return readBinary(Instruction::FRem, at);
            if (word == "fcmp")
              return readCompare(Instruction::FCmp, at);
            if (word == "fneg")
              return readFNeg(at);
            if (word == "fptrunc")
              return readCast(Instruction::FPTrunc, at);
            if (word == "fpext")
              return readCast(Instruction::FPExt, at);
            if (word == "fptoui")
              return readCast(Instruction::FPToUI, at);
            if (word == "fptosi")
              return readCast(Instruction::FPToSI, at);
            if (word == "fence")
              return readFence();
            if (word == "freeze")
              return readFreeze();
            break;
          case 'g':
            if (word == "getelementptr")
              return readGetElementPtr(at);
            break;
          case 'i':
            if (word == "icmp")
              return readCompare(Instruction::ICmp, at);
            if (word == "invoke")
              return readInvoke(at);
            if (word == "inttoptr")
              return readCast(Instruction::IntToPtr, at);
            if (word == "insertvalue")
              return readInsertValue(at);
            if (word == "insertelement")
              return readInsertElement(at);
            break;
          case 'l':
            if (word == "load")
              return readLoad(at);
            if (word == "lshr")
              return readBinary(Instruction::LShr, at);
            if (word == "landingpad")
              return readLandingPad(at);
            break;
          case 'm':
            if (word == "mul")
              return readBinary(Instruction::Mul, at);
            if (word == "musttail")
            {
              needWord("call");
              return readCall(Instruction::FlagTail | Instruction::FlagMustTail, at);
            }
            break;
          case 'n':
            if (word == "notail")
            {
              needWord("call");
              return readCall(0, at);
            }
            break;
          case 'o':
            if (word == "or")
              return readBinary(Instruction::Or, at);
            break;
          case 'p':
            if (word == "phi")
              return readPhi(at);
            if (word == "ptrtoint")
              return readCast(Instruction::PtrToInt, at);
            break;
          case 'r':
            if (word == "ret")
              return readReturn(at);
            if (word == "resume")
              return readResume(at);
            break;
          case 's':
            if (word == "store")
              return readStore(at);
            if (word == "sub")
              return readBinary(Instruction::Sub, at);
            if (word == "sext")
              return readCast(Instruction::SExt, at);
            if (word == "select")
              return readSelect(at);
            if (word == "sdiv")
              return readBinary(Instruction::SDiv, at);
            if (word == "srem")
              return readBinary(Instruction::SRem, at);
            if (word == "shl")
              return readBinary(Instruction::Shl, at);
            if (word == "sitofp")
              return readCast(Instruction::SIToFP, at);
            if (word == "switch")
              return readSwitch(at);
            if (word == "shufflevector")
              return readShuffleVector(at);
            break;
          case 't':
            if (word == "tail")
            {
              needWord("call");
              return readCall(Instruction::FlagTail, at);
            }
            if (word == "trunc")
              return readCast(Instruction::Trunc, at);
            break;
          case 'u':
            if (word == "unreachable")
            {
              auto* instruction = make<UnreachableInst>(voidTy, 0);
              readAttachments(instruction, false);
              return instruction;
            }
            if (word == "udiv")
              return readBinary(Instruction::UDiv, at);
            if (word == "urem")
              return readBinary(Instruction::URem, at);
            if (word == "uitofp")
              return readCast(Instruction::UIToFP, at);
            break;
          case 'x':
            if (word == "xor")
              return readBinary(Instruction::Xor, at);
            break;
          case 'z':
            if (word == "zext")
              return readCast(Instruction::ZExt, at);
            break;
          default: break;
        }
        fail(at, "an instruction kir does not read: '" + std::string(word) + "'");
      }

      void skipFastMathFlags()
      {
        for (;;)
        {
          std::string_view word = peekWord();
          if (word == "fast" || word == "nnan" || word == "ninf" || word == "nsz" || word == "arcp" || word == "contract" ||
              word == "afn" || word == "reassoc")
            p += word.size();
          else
            return;
        }
      }

      Instruction* readBinary(unsigned opcode, const char* at)
      {
        bool isFloat = opcode == Instruction::FAdd || opcode == Instruction::FSub || opcode == Instruction::FMul ||
                       opcode == Instruction::FDiv || opcode == Instruction::FRem;
        if (isFloat)
          skipFastMathFlags();
        else
          for (;;)
          {
            std::string_view word = peekWord();
            if (word == "nuw" || word == "nsw" || word == "exact" || word == "disjoint")
              p += word.size();
            else
              break;
          }
        Type* type = readType();
        if (isFloat ? !type->isFPOrFPVectorTy() : !type->isIntOrIntVectorTy())
          fail(at, std::string("an operand of '") + Instruction::opcodeName(opcode) + "' of type " + type->text());
        Value* left = operand(type);
        need(',', "','");
        Value* right = operand(type);
        auto* instruction = makeWithOpcode<BinaryOperator>(type, opcode, 2);
        instruction->operandList[0] = left;
        instruction->operandList[1] = right;
        noteUses(instruction);
        noteVector(type);
        readAttachments(instruction, false);
        return instruction;
      }

      Instruction* readFNeg(const char* at)
      {
        skipFastMathFlags();
        Type* type = readType();
        if (!type->isFPOrFPVectorTy())
          fail(at, "an operand of 'fneg' of type " + type->text());
        auto* instruction = makeWithOpcode<UnaryOperator>(type, Instruction::FNeg, 1);
        instruction->operandList[0] = operand(type);
        noteUses(instruction);
        noteVector(type);
        readAttachments(instruction, false);
        return instruction;
      }

      Instruction* readFreeze()
      {
        Type* type = readType();
        auto* instruction = make<FreezeInst>(type, 1);
        instruction->operandList[0] = operand(type);
        noteUses(instruction);
        noteVector(type);
        readAttachments(instruction, false);
        return instruction;
      }

      Instruction* readCast(unsigned opcode, const char* at)
      {
        while (eatWord("nneg") || eatWord("nuw") || eatWord("nsw"))
        {
        }
        Type* from = readType();
        Value* value = operand(from);
        needWord("to");
        Type* to = readType();
        checkCast(opcode, from, to, at);
        auto* instruction = makeWithOpcode<CastInst>(to, opcode, 1);
        instruction->operandList[0] = value;
        noteUses(instruction);
        noteVector(from);
        noteVector(to);
        readAttachments(instruction, false);
        return instruction;
      }

      Instruction* readCompare(unsigned opcode, const char* at)
      {
        if (opcode == Instruction::FCmp)
          skipFastMathFlags();
        std::string_view word = takeWord();
        CmpInst::Predicate predicate;
        if (opcode == Instruction::ICmp)
        {
          if (word == "eq")
            predicate = CmpInst::ICMP_EQ;
          else if (word == "ne")
            predicate = CmpInst::ICMP_NE;
          else if (word == "slt")
            predicate = CmpInst::ICMP_SLT;
          else if (word == "sgt")
            predicate = CmpInst::ICMP_SGT;
          else if (word == "sle")
            predicate = CmpInst::ICMP_SLE;
          else if (word == "sge")
            predicate = CmpInst::ICMP_SGE;
          else if (word == "ult")
            predicate = CmpInst::ICMP_ULT;
          else if (word == "ugt")
            predicate = CmpInst::ICMP_UGT;
          else if (word == "ule")
            predicate = CmpInst::ICMP_ULE;
          else if (word == "uge")
            predicate = CmpInst::ICMP_UGE;
          else
            fail(at, "expected an icmp predicate");
        }
        else
        {
          static const char* const names[] = {"false", "oeq", "ogt", "oge", "olt", "ole", "one", "ord",
                                              "uno",   "ueq", "ugt", "uge", "ult", "ule", "une", "true"};
          unsigned i = 0;
          while (i < 16 && word != names[i])
            i++;
          if (i == 16)
            fail(at, "expected an fcmp predicate");
          predicate = CmpInst::Predicate(i);
        }
        Type* type = readType();
        if (opcode == Instruction::ICmp ? !type->isIntOrIntVectorTy() && !type->isPtrOrPtrVectorTy() : !type->isFPOrFPVectorTy())
          fail(at, "a compare's operands of type " + type->text());
        Value* left = operand(type);
        need(',', "','");
        Value* right = operand(type);
        Type* result = type->isVectorTy() ? types.vectorType(i1, type->elements) : i1;
        CmpInst* instruction = opcode == Instruction::ICmp ? static_cast<CmpInst*>(make<ICmpInst>(result, 2))
                                                           : static_cast<CmpInst*>(make<FCmpInst>(result, 2));
        instruction->predicate = predicate;
        instruction->operandList[0] = left;
        instruction->operandList[1] = right;
        noteUses(instruction);
        noteVector(type);
        readAttachments(instruction, false);
        return instruction;
      }

      Instruction* readSelect(const char* at)
      {
        skipFastMathFlags();
        Type* conditionType = readType();
        Value* condition = operand(conditionType);
        need(',', "','");
        Type* type = readType();
        Value* whenTrue = operand(type);
        need(',', "','");
        Type* otherType = readType();
        Value* whenFalse = operand(otherType);
        if (otherType != type)
          fail(at, "a select's values of two types");
        if (conditionType != i1 && !(conditionType->isVectorTy() && conditionType->element == i1))
          fail(at, "a select's condition of type " + conditionType->text());
        auto* instruction = make<SelectInst>(type, 3);
        instruction->operandList[0] = condition;
        instruction->operandList[1] = whenTrue;
        instruction->operandList[2] = whenFalse;
        noteUses(instruction);
        noteVector(type);
        noteVector(conditionType);
        readAttachments(instruction, false);
        return instruction;
      }

      Instruction* readAlloca()
      {
        eatWord("inalloca");
        Type* allocated = readType();
        Value* count = nullptr;
        llvm::Align align;
        bool hasAlign = false;
        skip();
        bool attachment = false;
        while (*p == ',')
        {
          const char* comma = p++;
          skip();
          if (eatWord("align"))
          {
            uint64_t value = readUnsigned();
            if (value == 0 || (value & (value - 1)))
              fail(p, "an alignment that is not a power of two");
            align = llvm::Align(value);
            hasAlign = true;
          }
          else if (*p == '!')
          {
            p = comma + 1;
            attachment = true;
            break;
          }
          else if (peekWord() == "addrspace")
            fail(p, "an address space other than 0");
          else
          {
            if (count)
              fail(p, "an alloca's second count");
            count = typedOperand();
            if (!count->type->isIntegerTy())
              fail(p, "an alloca's count of a type other than an integer");
          }
          skip();
        }
        if (!allocated->laidOut)
          DataLayout::layOut(allocated);
        if (!hasAlign)
          align = llvm::Align(uint64_t(1) << allocated->prefAlignLog2);
        auto* instruction = make<AllocaInst>(ptrTy, 1);
        instruction->allocatedType = allocated;
        instruction->align = align;
        instruction->operandList[0] = count ? count : smallInteger(i32, 1);
        noteUses(instruction);
        noteVector(allocated);
        readAttachments(instruction, attachment);
        return instruction;
      }

      Instruction* readLoad(const char* at)
      {
        bool atomic = eatWord("atomic");
        bool isVolatile = eatWord("volatile");
        Type* type = readType();
        need(',', "','");
        Type* pointerType = readType();
        if (pointerType != ptrTy)
          fail(at, "a load from a value of type " + pointerType->text());
        Value* pointer = operand(ptrTy);
        auto* instruction = make<LoadInst>(type, 1);
        instruction->operandList[0] = pointer;
        if (isVolatile)
          instruction->flags |= Instruction::FlagVolatile;
        if (atomic)
        {
          instruction->syncScope = readSyncScope();
          instruction->ordering = readOrdering();
          if (instruction->ordering == llvm::AtomicOrdering::Release || instruction->ordering == llvm::AtomicOrdering::AcquireRelease)
            fail(at, "a load with release ordering");
        }
        if (!type->laidOut)
          DataLayout::layOut(type);
        instruction->align = llvm::Align(uint64_t(1) << type->abiAlignLog2);
        readOptionalAlign(instruction->align, atomic);
        noteUses(instruction);
        noteVector(type);
        readAttachments(instruction, false);
        return instruction;
      }

      Instruction* readStore(const char* at)
      {
        bool atomic = eatWord("atomic");
        bool isVolatile = eatWord("volatile");
        Type* type = readType();
        Value* value = operand(type);
        need(',', "','");
        Type* pointerType = readType();
        if (pointerType != ptrTy)
          fail(at, "a store to a value of type " + pointerType->text());
        Value* pointer = operand(ptrTy);
        auto* instruction = make<StoreInst>(voidTy, 2);
        instruction->operandList[0] = value;
        instruction->operandList[1] = pointer;
        if (isVolatile)
          instruction->flags |= Instruction::FlagVolatile;
        if (atomic)
        {
          instruction->syncScope = readSyncScope();
          instruction->ordering = readOrdering();
          if (instruction->ordering == llvm::AtomicOrdering::Acquire || instruction->ordering == llvm::AtomicOrdering::AcquireRelease)
            fail(at, "a store with acquire ordering");
        }
        if (!type->laidOut)
          DataLayout::layOut(type);
        instruction->align = llvm::Align(uint64_t(1) << type->abiAlignLog2);
        readOptionalAlign(instruction->align, atomic);
        noteUses(instruction);
        noteVector(type);
        readAttachments(instruction, false);
        return instruction;
      }

      Instruction* readFence()
      {
        auto* instruction = make<FenceInst>(voidTy, 0);
        instruction->syncScope = readSyncScope();
        instruction->ordering = readOrdering();
        readAttachments(instruction, false);
        return instruction;
      }

      Instruction* readCmpXchg(const char* at)
      {
        bool weak = eatWord("weak");
        bool isVolatile = eatWord("volatile");
        Type* pointerType = readType();
        if (pointerType != ptrTy)
          fail(at, "a cmpxchg of a value of type " + pointerType->text());
        Value* pointer = operand(ptrTy);
        need(',', "','");
        Type* type = readType();
        Value* compare = operand(type);
        need(',', "','");
        Type* newType = readType();
        Value* replacement = operand(newType);
        if (newType != type)
          fail(at, "a cmpxchg's values of two types");
        Type* result = types.structType({type, i1}, false);
        auto* instruction = make<AtomicCmpXchgInst>(result, 3);
        instruction->operandList[0] = pointer;
        instruction->operandList[1] = compare;
        instruction->operandList[2] = replacement;
        if (weak)
          instruction->flags |= Instruction::FlagWeak;
        if (isVolatile)
          instruction->flags |= Instruction::FlagVolatile;
        instruction->syncScope = readSyncScope();
        instruction->ordering = readOrdering();
        instruction->failureOrdering = readOrdering();
        if (!type->laidOut)
          DataLayout::layOut(type);
        instruction->align = llvm::Align(type->storeSize ? llvm::PowerOf2Ceil(type->storeSize) : 1);
        readOptionalAlign(instruction->align, false);
        noteUses(instruction);
        readAttachments(instruction, false);
        return instruction;
      }

      Instruction* readAtomicRMW(const char* at)
      {
        bool isVolatile = eatWord("volatile");
        std::string_view word = takeWord();
        static const char* const names[] = {"xchg", "add", "sub", "and",  "nand", "or",   "xor",  "max",      "min",
                                            "umax", "umin", "fadd", "fsub", "fmax", "fmin", "uinc_wrap", "udec_wrap"};
        unsigned operation = 0;
        while (operation < 17 && word != names[operation])
          operation++;
        if (operation == 17)
          fail(at, "an unknown atomicrmw operation");
        Type* pointerType = readType();
        if (pointerType != ptrTy)
          fail(at, "an atomicrmw of a value of type " + pointerType->text());
        Value* pointer = operand(ptrTy);
        need(',', "','");
        Type* type = readType();
        Value* value = operand(type);
        auto* instruction = make<AtomicRMWInst>(type, 2);
        instruction->operation = AtomicRMWInst::BinOp(operation);
        instruction->operandList[0] = pointer;
        instruction->operandList[1] = value;
        if (isVolatile)
          instruction->flags |= Instruction::FlagVolatile;
        instruction->syncScope = readSyncScope();
        instruction->ordering = readOrdering();
        if (!type->laidOut)
          DataLayout::layOut(type);
        instruction->align = llvm::Align(type->storeSize ? llvm::PowerOf2Ceil(type->storeSize) : 1);
        readOptionalAlign(instruction->align, false);
        noteUses(instruction);
        readAttachments(instruction, false);
        return instruction;
      }

      Instruction* readGetElementPtr(const char* at)
      {
        bool inBounds = false;
        for (;;)
        {
          std::string_view word = peekWord();
          if (word == "inbounds")
            inBounds = true;
          else if (word != "nuw" && word != "nusw")
            break;
          p += word.size();
        }
        Type* source = readType();
        need(',', "','");
        Type* pointerType = readType();
        Value* pointer = operand(pointerType);
        if (!pointerType->isPtrOrPtrVectorTy())
          fail(at, "a GEP of a value of type " + pointerType->text());
        operands.clear();
        operands.push_back(pointer);
        bool attachment = false;
        Type* indexed = source;
        bool vector = pointerType->isVectorTy();
        while (eat(','))
        {
          skip();
          if (*p == '!')
          {
            attachment = true;
            break;
          }
          Type* indexType = readType();
          Value* index = operand(indexType);
          if (!indexType->isIntOrIntVectorTy())
            fail(at, "a GEP index of type " + indexType->text());
          vector = vector || indexType->isVectorTy();
          if (operands.size() > 1)
          {
            if (indexed->id == Type::StructTyID)
            {
              auto* constant = llvm::dyn_cast<ConstantInt>(index);
              if (!constant || constant->value.getZExtValue() >= indexed->count)
                fail(at, "a GEP's struct index that is not a constant in range");
              indexed = indexed->contained[constant->value.getZExtValue()];
            }
            else if (indexed->id == Type::ArrayTyID || indexed->id == Type::FixedVectorTyID)
              indexed = indexed->element;
            else
              fail(at, "a GEP indexing into a type that is not an aggregate");
          }
          operands.push_back(index);
        }
        Type* result = ptrTy;
        if (vector)
          fail(at, "a GEP of vectors");
        auto* instruction = make<GetElementPtrInst>(result, unsigned(operands.size()));
        std::copy(operands.begin(), operands.end(), instruction->operandList);
        instruction->sourceElementType = source;
        if (inBounds)
          instruction->flags |= Instruction::FlagInBounds;
        noteUses(instruction);
        noteVector(source);
        readAttachments(instruction, attachment);
        return instruction;
      }

      Instruction* readPhi(const char* at)
      {
        skipFastMathFlags();
        Type* type = readType();
        operands.clear();
        std::vector<BasicBlock*>& incoming = blocksScratch;
        incoming.clear();
        bool attachment = false;
        do
        {
          skip();
          if (*p == '!')
          {
            attachment = true;
            break;
          }
          need('[', "'[' before a phi's incoming value");
          operands.push_back(operand(type));
          need(',', "','");
          skip();
          if (*p != '%')
            fail(p, "expected a block's name");
          const char* blockAt = p;
          incoming.push_back(block(readName(), blockAt));
          need(']', "']' after a phi's incoming value");
        } while (eat(','));
        if (operands.empty())
          fail(at, "a phi without incoming values");
        auto* instruction = make<PHINode>(type, unsigned(operands.size()));
        std::copy(operands.begin(), operands.end(), instruction->operandList);
        instruction->incomingBlocks = arena.array<BasicBlock*>(incoming.size());
        std::copy(incoming.begin(), incoming.end(), instruction->incomingBlocks);
        noteUses(instruction);
        noteVector(type);
        readAttachments(instruction, attachment);
        return instruction;
      }

      Instruction* readReturn(const char* at)
      {
        Type* type = readType();
        Type* expected = currentFunction->getReturnType();
        if (type != expected)
          fail(at, "a return of type " + type->text() + " from a function that returns " + expected->text());
        if (type->isVoidTy())
        {
          auto* instruction = make<ReturnInst>(voidTy, 0);
          readAttachments(instruction, false);
          return instruction;
        }
        auto* instruction = make<ReturnInst>(voidTy, 1);
        instruction->operandList[0] = operand(type);
        noteUses(instruction);
        readAttachments(instruction, false);
        return instruction;
      }

      Instruction* readBranch(const char* at)
      {
        Type* type = readType();
        if (type == types.labelType())
        {
          skip();
          if (*p != '%')
            fail(p, "expected a block's name");
          const char* blockAt = p;
          auto* instruction = make<BranchInst>(voidTy, 0);
          instruction->successors[0] = block(readName(), blockAt);
          readAttachments(instruction, false);
          return instruction;
        }
        if (type != i1)
          fail(at, "a branch's condition of type " + type->text());
        Value* condition = operand(i1);
        need(',', "','");
        BasicBlock* whenTrue = readBlockReference();
        need(',', "','");
        BasicBlock* whenFalse = readBlockReference();
        auto* instruction = make<BranchInst>(voidTy, 1);
        instruction->operandList[0] = condition;
        instruction->successors[0] = whenTrue;
        instruction->successors[1] = whenFalse;
        noteUses(instruction);
        readAttachments(instruction, false);
        return instruction;
      }

      Instruction* readSwitch(const char* at)
      {
        Type* type = readType();
        if (!type->isIntegerTy())
          fail(at, "a switch on a value of type " + type->text());
        Value* condition = operand(type);
        need(',', "','");
        BasicBlock* defaultDest = readBlockReference();
        need('[', "'[' before a switch's cases");
        std::vector<ConstantInt*> values;
        std::vector<BasicBlock*>& dests = blocksScratch;
        dests.clear();
        for (;;)
        {
          skipLines();
          if (*p == ']')
          {
            p++;
            break;
          }
          Type* caseType = readType();
          if (caseType != type)
            fail(p, "a switch case of another type than its condition");
          Value* value = operand(type);
          if (value->kind != Value::ConstantIntVal)
            fail(p, "a switch case that is not an integer constant");
          need(',', "','");
          values.push_back(static_cast<ConstantInt*>(value));
          dests.push_back(readBlockReference());
        }
        auto* instruction = make<SwitchInst>(voidTy, 1);
        instruction->operandList[0] = condition;
        instruction->defaultDest = defaultDest;
        instruction->caseCount = unsigned(values.size());
        instruction->caseValues = arena.array<ConstantInt*>(values.size());
        std::copy(values.begin(), values.end(), instruction->caseValues);
        instruction->caseDests = arena.array<BasicBlock*>(dests.size());
        std::copy(dests.begin(), dests.end(), instruction->caseDests);
        noteUses(instruction);
        readAttachments(instruction, false);
        return instruction;
      }

      Instruction* readResume(const char* at)
      {
        Type* type = readType();
        if (type->isVoidTy())
          fail(at, "a resume of void");
        auto* instruction = make<ResumeInst>(voidTy, 1);
        instruction->operandList[0] = operand(type);
        noteUses(instruction);
        readAttachments(instruction, false);
        return instruction;
      }

      Instruction* readLandingPad(const char* at)
      {
        Type* type = readType();
        bool cleanup = eatWord("cleanup");
        operands.clear();
        uint64_t filterBits = 0;
        for (;;)
        {
          std::string_view word = peekWord();
          bool filter = word == "filter";
          if (word != "catch" && !filter)
            break;
          p += word.size();
          Type* clauseType = readType();
          Value* clause = operand(clauseType);
          if (clause->kind > Value::ConstantTokenNoneVal)
            fail(at, "a landingpad's clause that is not a constant");
          if (filter)
          {
            if (!clauseType->isArrayTy())
              fail(at, "a filter clause that is not an array");
            if (operands.size() >= 64)
              fail(at, "a landingpad with more than 64 clauses");
            filterBits |= uint64_t(1) << operands.size();
          }
          operands.push_back(clause);
        }
        if (!cleanup && operands.empty())
          fail(at, "a landingpad with no clauses that is not a cleanup");
        auto* instruction = make<LandingPadInst>(type, unsigned(operands.size()));
        std::copy(operands.begin(), operands.end(), instruction->operandList);
        if (cleanup)
          instruction->flags |= Instruction::FlagCleanup;
        instruction->filterBits = filterBits;
        noteUses(instruction);
        readAttachments(instruction, false);
        return instruction;
      }

      // A funclet's destination where it may unwind to its caller: `unwind to caller` (null) or `unwind label %b`.
      BasicBlock* readUnwindDestination()
      {
        needWord("unwind");
        if (eatWord("to"))
        {
          needWord("caller");
          return nullptr;
        }
        return readBlockReference();
      }

      // `within <parent>`: the parent pad, a token (`none`, or a pad's value).
      Value* readParentPad()
      {
        needWord("within");
        return operand(types.tokenType());
      }

      // `catchswitch within <parent> [label %h, ...] unwind <destination>`.
      Instruction* readCatchSwitch()
      {
        Value* parentPad = readParentPad();
        need('[', "'[' before a catchswitch's handlers");
        std::vector<BasicBlock*>& handlers = blocksScratch;
        handlers.clear();
        do
          handlers.push_back(readBlockReference());
        while (eat(','));
        need(']', "']' after a catchswitch's handlers");
        auto* instruction = make<CatchSwitchInst>(types.tokenType(), 1);
        instruction->operandList[0] = parentPad;
        instruction->handlerCount = unsigned(handlers.size());
        instruction->handlers = arena.array<BasicBlock*>(handlers.size());
        std::copy(handlers.begin(), handlers.end(), instruction->handlers);
        instruction->unwindDest = readUnwindDestination();
        noteUses(instruction);
        readAttachments(instruction, false);
        return instruction;
      }

      // `catchpad within %s [<args>]`, `cleanuppad within <parent> [<args>]`.
      Instruction* readFuncletPad(unsigned opcode)
      {
        Value* parentPad = readParentPad();
        need('[', "'[' before a pad's arguments");
        operands.clear();
        operands.push_back(parentPad);
        skip();
        if (*p != ']')
          do
            operands.push_back(typedOperand());
          while (eat(','));
        need(']', "']' after a pad's arguments");
        auto* instruction = makeWithOpcode<FuncletPadInst>(types.tokenType(), opcode, unsigned(operands.size()));
        std::copy(operands.begin(), operands.end(), instruction->operandList);
        noteUses(instruction);
        readAttachments(instruction, false);
        return instruction;
      }

      // `catchret from %p to label %b`.
      Instruction* readCatchReturn()
      {
        needWord("from");
        Value* pad = operand(types.tokenType());
        needWord("to");
        auto* instruction = make<CatchReturnInst>(voidTy, 1);
        instruction->operandList[0] = pad;
        instruction->successor = readBlockReference();
        noteUses(instruction);
        readAttachments(instruction, false);
        return instruction;
      }

      // `cleanupret from %p unwind <destination>`.
      Instruction* readCleanupReturn()
      {
        needWord("from");
        Value* pad = operand(types.tokenType());
        auto* instruction = make<CleanupReturnInst>(voidTy, 1);
        instruction->operandList[0] = pad;
        instruction->unwindDest = readUnwindDestination();
        noteUses(instruction);
        readAttachments(instruction, false);
        return instruction;
      }

      unsigned* readIndices(unsigned& count, bool& attachment)
      {
        std::vector<unsigned> indices;
        attachment = false;
        while (eat(','))
        {
          skip();
          if (*p == '!')
          {
            attachment = true;
            break;
          }
          uint64_t index = readUnsigned();
          if (index > UINT32_MAX)
            fail(p, "an index too large");
          indices.push_back(unsigned(index));
        }
        if (indices.empty())
          fail(p, "expected an index");
        count = unsigned(indices.size());
        unsigned* list = arena.array<unsigned>(indices.size());
        std::copy(indices.begin(), indices.end(), list);
        return list;
      }

      Type* indexedType(Type* type, const unsigned* indices, unsigned count, const char* at)
      {
        for (unsigned i = 0; i < count; ++i)
        {
          if (type->id == Type::StructTyID)
          {
            if (indices[i] >= type->count)
              fail(at, "an index out of the struct's range");
            type = type->contained[indices[i]];
          }
          else if (type->id == Type::ArrayTyID)
          {
            if (indices[i] >= type->elements)
              fail(at, "an index out of the array's range");
            type = type->element;
          }
          else
            fail(at, "an index into a value that is not an aggregate");
        }
        return type;
      }

      Instruction* readExtractValue(const char* at)
      {
        Type* type = readType();
        Value* aggregateValue = operand(type);
        unsigned count = 0;
        bool attachment = false;
        unsigned* indices = readIndices(count, attachment);
        Type* result = indexedType(type, indices, count, at);
        auto* instruction = make<ExtractValueInst>(result, 1);
        instruction->operandList[0] = aggregateValue;
        instruction->indexList = indices;
        instruction->indexCount = count;
        noteUses(instruction);
        noteVector(result);
        readAttachments(instruction, attachment);
        return instruction;
      }

      Instruction* readInsertValue(const char* at)
      {
        Type* type = readType();
        Value* aggregateValue = operand(type);
        need(',', "','");
        Type* elementType = readType();
        Value* element = operand(elementType);
        unsigned count = 0;
        bool attachment = false;
        unsigned* indices = readIndices(count, attachment);
        if (indexedType(type, indices, count, at) != elementType)
          fail(at, "an insertvalue of a value of another type than the place's");
        auto* instruction = make<InsertValueInst>(type, 2);
        instruction->operandList[0] = aggregateValue;
        instruction->operandList[1] = element;
        instruction->indexList = indices;
        instruction->indexCount = count;
        noteUses(instruction);
        noteVector(elementType);
        readAttachments(instruction, attachment);
        return instruction;
      }

      Instruction* readExtractElement(const char* at)
      {
        Type* type = readType();
        Value* vector = operand(type);
        need(',', "','");
        Value* index = typedOperand();
        if (!type->isVectorTy() || !index->type->isIntegerTy())
          fail(at, "an extractelement of a value that is not a vector");
        auto* instruction = make<ExtractElementInst>(type->element, 2);
        instruction->operandList[0] = vector;
        instruction->operandList[1] = index;
        noteUses(instruction);
        noteVector(type);
        readAttachments(instruction, false);
        return instruction;
      }

      Instruction* readInsertElement(const char* at)
      {
        Type* type = readType();
        Value* vector = operand(type);
        need(',', "','");
        Value* element = typedOperand();
        need(',', "','");
        Value* index = typedOperand();
        if (!type->isVectorTy() || element->type != type->element || !index->type->isIntegerTy())
          fail(at, "an insertelement of mismatched types");
        auto* instruction = make<InsertElementInst>(type, 3);
        instruction->operandList[0] = vector;
        instruction->operandList[1] = element;
        instruction->operandList[2] = index;
        noteUses(instruction);
        noteVector(type);
        readAttachments(instruction, false);
        return instruction;
      }

      Instruction* readShuffleVector(const char* at)
      {
        Type* type = readType();
        Value* left = operand(type);
        need(',', "','");
        Type* otherType = readType();
        Value* right = operand(otherType);
        need(',', "','");
        Type* maskType = readType();
        Value* mask = operand(maskType);
        if (!type->isVectorTy() || otherType != type || !maskType->isVectorTy() || maskType->element != i32)
          fail(at, "a shufflevector of mismatched types");
        std::vector<int> elements;
        if (auto* data = llvm::dyn_cast<ConstantDataSequential>(mask))
          for (unsigned i = 0; i < data->getNumElements(); ++i)
            elements.push_back(int(int32_t(data->getElementAsInteger(i))));
        else if (auto* vectorConstant = llvm::dyn_cast<ConstantVector>(mask))
          for (unsigned i = 0; i < vectorConstant->operandCount; ++i)
          {
            Constant* element = vectorConstant->operandList[i];
            elements.push_back(element->kind == Value::ConstantIntVal ? int(static_cast<ConstantInt*>(element)->getSExtValue()) : -1);
          }
        else if (mask->kind == Value::ConstantAggregateZeroVal)
          elements.assign(maskType->elements, 0);
        else if (llvm::isa<UndefValue>(mask))
          elements.assign(maskType->elements, -1);
        else
          fail(at, "a shufflevector's mask that is not a constant");
        auto* instruction = make<ShuffleVectorInst>(types.vectorType(type->element, maskType->elements), 2);
        instruction->operandList[0] = left;
        instruction->operandList[1] = right;
        instruction->maskCount = unsigned(elements.size());
        instruction->maskList = arena.array<int>(elements.size());
        std::copy(elements.begin(), elements.end(), instruction->maskList);
        noteUses(instruction);
        noteVector(type);
        readAttachments(instruction, false);
        return instruction;
      }

      // Calls and invokes: [cconv] [ret attrs] <type> <callee>(<args>) [fn attrs] [bundles].
      struct CallParts
      {
        CallingConv::ID convention = CallingConv::C;
        AttributeSets sets;
        FunctionType* functionType = nullptr;
        Value* callee = nullptr;
        bool bundles = false;
        Value* funclet = nullptr;
      };

      CallParts readCallParts(const char* at)
      {
        CallParts parts;
        skipFastMathFlags();
        parts.convention = readCallingConvention();
        readAttributes(parts.sets.result, false);
        if (peekWord() == "addrspace")
          fail(p, "an address space other than 0");
        Type* type = readType();
        // The callee.
        skip();
        const char* calleeAt = p;
        InlineAsm* inlineAsm = nullptr;
        if (*p == '@')
        {
          Name name = readName();
          parts.callee = global(name, calleeAt);
        }
        else if (*p == '%')
          parts.callee = operand(ptrTy);
        else if (peekWord() == "asm")
        {
          takeWord();
          bool sideEffects = false, alignStack = false, intel = false, canThrow = false;
          for (;;)
          {
            std::string_view word = peekWord();
            if (word == "sideeffect")
              sideEffects = true;
            else if (word == "alignstack")
              alignStack = true;
            else if (word == "inteldialect")
              intel = true;
            else if (word == "unwind")
              canThrow = true;
            else
              break;
            p += word.size();
          }
          std::string_view text = readString();
          need(',', "',' after inline asm's text");
          std::string_view constraints = readString();
          inlineAsm = arena.make<InlineAsm>(ptrTy, nullptr, text, constraints);
          inlineAsm->sideEffects = sideEffects;
          inlineAsm->alignStack = alignStack;
          inlineAsm->intelDialect = intel;
          inlineAsm->canThrow = canThrow;
          parts.callee = inlineAsm;
          currentFunction->hasInlineAsm = true;
        }
        else if (peekWord() == "null")
        {
          takeWord();
          parts.callee = module.nullValue(ptrTy);
        }
        else
          fail(calleeAt, "a callee kir does not read");
        // The arguments.
        need('(', "'(' before a call's arguments");
        operands.clear();
        std::vector<Type*> argumentTypes;
        if (!eat(')'))
        {
          do
          {
            skip();
            if (p[0] == '.' && p[1] == '.' && p[2] == '.')
              fail(p, "a musttail call's '...'");
            Type* argumentType = readType();
            AttributeSet set;
            readAttributes(set, false);
            Value* value;
            skip();
            if (argumentType == types.metadataType())
              value = readMetadataOperand();
            else
              value = operand(argumentType);
            parts.sets.parameters.push_back(set);
            argumentTypes.push_back(argumentType);
            operands.push_back(value);
            noteVector(argumentType);
          } while (eat(','));
          need(')', "')' after a call's arguments");
        }
        readAttributes(parts.sets.function, true);
        // Operand bundles: kpp writes only Windows' `[ "funclet"(token %p) ]`, inside a funclet (CallBase::funclet); any other
        // would have operands kir does not count as uses.
        if (peek() == '[')
        {
          p++;
          skip();
          const char* bundleAt = p;
          if (readString() != "funclet")
            fail(bundleAt, "an operand bundle other than \"funclet\", which kir does not take");
          need('(', "'(' after an operand bundle's name");
          parts.funclet = typedOperand();
          need(')', "')' after an operand bundle's operand");
          if (peek() == ',')
            fail(p, "an operand bundle besides \"funclet\", which kir does not take");
          need(']', "']' after an operand bundle");
          parts.bundles = true;
        }
        // The function type: written whole, or the result's type and the arguments'.
        if (type->isFunctionTy())
          parts.functionType = static_cast<FunctionType*>(type);
        else
        {
          for (unsigned i = 0; i < argumentTypes.size(); ++i)
            if (argumentTypes[i] == types.metadataType())
            {
              // (an intrinsic's metadata parameter)
            }
          parts.functionType = static_cast<FunctionType*>(types.functionType(type, argumentTypes, false));
        }
        FunctionType* functionType = parts.functionType;
        if (functionType->count > operands.size() || (!functionType->varArg && functionType->count != operands.size()))
          fail(at, "a call with another number of arguments than its function type's parameters");
        for (unsigned i = 0; i < functionType->count; ++i)
          if (functionType->contained[i + 1] != argumentTypes[i])
            fail(at, "a call's argument " + std::to_string(i) + " of type " + argumentTypes[i]->text() + ", where its function type has " +
                       functionType->contained[i + 1]->text());
        noteVector(functionType->contained[0]);
        if (inlineAsm)
          inlineAsm->functionType = functionType;
        if (auto* called = llvm::dyn_cast<Function>(parts.callee))
        {
          if (called->hasFnAttribute(Attribute::ReturnsTwice))
            currentFunction->callsReturnsTwice = true;
          if (called->intrinsic == Intrinsic::x86_other)
            currentFunction->hasVectors = true; // (beyondTpde: llvm.x86.* is LLVM's)
        }
        if (parts.sets.function.hasAttribute(Attribute::ReturnsTwice))
          currentFunction->callsReturnsTwice = true;
        return parts;
      }

      Value* readMetadataOperand()
      {
        skip();
        if (*p != '!')
          fail(p, "expected metadata");
        if (isDigit(p[1]))
          return arena.make<MetadataAsValue>(types.metadataType(), readMetadataReference());
        // (inline metadata: !{}, !DIExpression(...), !"text")
        const char* from = p;
        int depth = 0;
        p++;
        if (*p == '"')
          readString();
        else
        {
          while (isNameChar(*p))
            p++;
          if (*p == '{' || *p == '(')
          {
            char open = *p, close = open == '{' ? '}' : ')';
            depth = 1;
            p++;
            while (depth > 0 && p != end)
            {
              if (*p == open)
                depth++;
              else if (*p == close)
                depth--;
              p++;
            }
          }
        }
        (void)from;
        return arena.make<MetadataAsValue>(types.metadataType(), ~0u);
      }

      template<typename T>
      T* makeCall(const CallParts& parts, unsigned opcode)
      {
        Type* result = parts.functionType->contained[0];
        T* instruction = make<T>(result, unsigned(operands.size()));
        (void)opcode;
        std::copy(operands.begin(), operands.end(), instruction->operandList);
        instruction->functionType = parts.functionType;
        instruction->callee = parts.callee;
        instruction->callingConv = parts.convention;
        instruction->attributes = makeList(parts.sets);
        instruction->bundles = parts.bundles;
        noteUses(instruction);
        if (parts.funclet)
        {
          instruction->funclet = parts.funclet;
          if (parts.funclet->kind == Value::MemoryUseVal)
          {
            auto* forward = static_cast<Forward*>(parts.funclet);
            forward->patches = arena.make<Patch>(Patch{&instruction->funclet, instruction, forward->patches});
          }
          else
            noteUse(parts.funclet, instruction);
        }
        if (parts.callee->kind == Value::MemoryUseVal || parts.callee->kind == Value::InstructionVal ||
            parts.callee->kind == Value::ArgumentVal)
        {
          // (an indirect call's callee is a use too, kept apart from the operands: LLVM's last operand)
          if (parts.callee->kind == Value::MemoryUseVal)
          {
            auto* forward = static_cast<Forward*>(parts.callee);
            forward->patches = arena.make<Patch>(Patch{&instruction->callee, instruction, forward->patches});
          }
          else
            noteUse(parts.callee, instruction);
        }
        return instruction;
      }

      Instruction* readCall(uint16_t flags, const char* at)
      {
        CallParts parts = readCallParts(at);
        auto* instruction = makeCall<CallInst>(parts, Instruction::Call);
        instruction->flags |= flags;
        readAttachments(instruction, false);
        return instruction;
      }

      Instruction* readInvoke(const char* at)
      {
        CallParts parts = readCallParts(at);
        auto* instruction = makeCall<InvokeInst>(parts, Instruction::Invoke);
        needWord("to");
        instruction->normalDest = readBlockReference();
        needWord("unwind");
        instruction->unwindDest = readBlockReference();
        readAttachments(instruction, false);
        return instruction;
      }

      void noteVector(Type* type)
      {
        if (type->isVectorTy())
          currentFunction->hasVectors = true;
      }

      Module& module;
      Arena& arena;
      TypeTable& types;
      const char* start;
      const char* p;
      const char* end;
      // The texts read, in order: the module's text, or its pieces (fromPieces), each with the base its own metadata ids
      // are numbered from (0: its ids are the module's).
      struct Part
      {
        const char* start;
        const char* end;
        uint32_t base;
        const char* firstClose; // the `}` that ends its first body, where that is known (KeptText::bodyEnds), else null
      };
      std::vector<Part> parts;
      uint32_t part = 0;
      uint32_t base = 0;
      const ModulePieces* placeholders = nullptr; // (pieces with placeholders: their tables)
      std::string definedAttributes;
      AttributeSet definedSet; // (definedAttributes read: addDefinedAttributes)
      bool definedRead = false;
      std::vector<uint32_t> functionParts; // (each function's part, by its index)

      void enter(uint32_t i)
      {
        part = i;
        start = parts[i].start;
        end = parts[i].end;
        base = parts[i].base;
      }
      Type* voidTy;
      Type* ptrTy;
      Type* i1;
      Type* i8;
      Type* i32;
      Type* i64;
      ConstantInt* smallIntegers[5][66] = {};
      NameTable<StructType*> namedTypes;
      NameTable<Comdat*> comdats;
      std::vector<StructType*> definedTypes;
      std::vector<AttributeSet> groups;
      std::vector<bool> groupDefined;
      std::vector<Deferred> deferredGlobals;
      std::vector<Personality> personalities;
      std::string moduleAsm;
      // A body's.
      Function* currentFunction = nullptr;
      BasicBlock* currentBlock = nullptr;
      NameTable<Local> locals;
      size_t forwards = 0;
      size_t undefinedBlocks = 0;
      std::vector<BasicBlock*> blocks;
      std::vector<DebugRecord> records;
      size_t pendingRecords = 0;
      std::vector<Value*> operands;
      std::vector<BasicBlock*> blocksScratch;
    };
  }

  std::unique_ptr<Module> readModule(const ModulePieces& pieces, std::string_view attributes, std::string& error)
  {
    auto module = std::make_unique<Module>();
    module->text = pieces.head;
    module->pieces = &pieces;
    module->definedAttributes = attributes;
    Reader reader(*module, pieces.head);
    reader.fromPieces(pieces, attributes);
    try
    {
      reader.read();
    }
    catch (const Failure& failure)
    {
      error = reader.where(failure.at) + ": " + failure.message;
      return nullptr;
    }
    return module;
  }

  std::unique_ptr<Module> readModule(std::string_view text, std::string& error)
  {
    auto module = std::make_unique<Module>();
    module->text = text;
    Reader reader(*module, text);
    try
    {
      reader.read();
    }
    catch (const Failure& failure)
    {
      error = reader.where(failure.at) + ": " + failure.message;
      return nullptr;
    }
    return module;
  }
}
