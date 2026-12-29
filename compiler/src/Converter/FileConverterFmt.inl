// FileConverterFmt.inl: FileConverter's members: {fmt}'s calls written as text pieces.

    // design.md 14's rewrite of {fmt}'s calls (OpenTTD's, 2026-11-30), as the printf rewrite does a printf's: a call
    // of `fmt::format` with a literal format, also through FMT_STRING (OpenTTD's Debug, GrfMsg, UserError, FatalError
    // and ShowInfo macros), is toString of pieces, and an `fmt::print` statement print of them: the format's text
    // between its replacement fields as literals (`{{` and `}}` its braces), each field its argument as the piece that
    // writes it so (`{:08X}` hexUpper(x, 8), `{:4.1f}` alignRight(fixed(x, 1), 4), `{:->{}}` alignRight(x, width,
    // '-')). An enumeration's `{}` is its number, as OpenTTD's formatter for enumerations writes it (core/format.hpp),
    // where the declarations give its type; where they do not, and the program has that formatter, the field is
    // fmtText(x), which the conversion writes in its place: an enumeration's number, any other value as it is (until
    // 2026-12-02 the value as it is, an enumeration's name). A field the pieces do not write leaves the call as it is (counted):
    // chrono's (`{:%Y-%m-%d}`), binary, a text's precision, `^`, a space or `L`, a width on a value of unknown type.
    struct FmtField
    {
      size_t arg = 0;                                      // the value's argument: the next one for `{}`, N for `{N}`
      size_t widthArg = SIZE_MAX, precisionArg = SIZE_MAX; // a width or precision an argument gives (`{:{}}`)
      int width = -1, precision = -1;
      std::string fill = " "; // one code point: its UTF-8 bytes, its literal's escapes decoded (`{:\xe2\x80\x87>3}`)
      char align = 0, sign = 0, type = 0;
      bool alternate = false, zero = false;
      std::string chrono; // a time's fields, strftime's (`{:%Y-%m-%d}`): the spec from its % to the field's }
    };
    // The format's raw text (its literals' contents, escapes as written) cut at its fields: segments[k] before
    // fields[k], the last after the last; arguments, how many the fields read. False when a field is one the rewrite
    // does not write (unsupported names it).
    static bool splitFmtFormat(const std::string& raw, bool rawLiteral, std::vector<std::string>& segments, std::vector<FmtField>& fields,
                               size_t& arguments, std::string& unsupported)
    {
      std::string segment;
      size_t next = 0;
      bool automatic = false, manual = false;
      arguments = 0;
      // an argument's index at p: digits, or none for the next one
      auto index = [&](size_t& p, size_t& out) -> bool
      {
        if (p < raw.size() && isdigit((unsigned char)raw[p]))
        {
          out = 0;
          while (p < raw.size() && isdigit((unsigned char)raw[p]))
            out = out * 10 + size_t(raw[p++] - '0');
          manual = true;
        }
        else if (p < raw.size() && (isalpha((unsigned char)raw[p]) || raw[p] == '_'))
        {
          unsupported = "a named argument";
          return false;
        }
        else
        {
          out = next++;
          automatic = true;
        }
        arguments = std::max(arguments, out + 1);
        return true;
      };
      // one byte of the text at p, an ordinary literal's escape decoded (rawLiteral: the bytes as they are), and where the
      // next one starts; false for an escape the rewrite does not read (\u, \U)
      auto byteAt = [&](size_t p, size_t& after, unsigned char& byte) -> bool
      {
        if (p >= raw.size())
          return false;
        if (rawLiteral || raw[p] != '\\')
        {
          byte = (unsigned char)raw[p];
          after = p + 1;
          return true;
        }
        if (p + 1 >= raw.size())
          return false;
        static const std::string escapes = "ntrabfv\\'\"?";
        static const char values[] = "\n\t\r\a\b\f\v\\'\"?";
        char e = raw[p + 1];
        if (size_t k = escapes.find(e); k != std::string::npos)
        {
          byte = (unsigned char)values[k];
          after = p + 2;
          return true;
        }
        unsigned value = 0;
        size_t q = p + 2, digits = 0;
        if (e == 'x')
          for (; q < raw.size() && isxdigit((unsigned char)raw[q]) && value <= 0xff; ++q, ++digits)
            value = value * 16 + unsigned(isdigit((unsigned char)raw[q]) ? raw[q] - '0' : (tolower((unsigned char)raw[q]) - 'a' + 10));
        else
          for (q = p + 1; q < raw.size() && q < p + 4 && raw[q] >= '0' && raw[q] <= '7'; ++q, ++digits)
            value = value * 8 + unsigned(raw[q] - '0');
        if (digits == 0 || value > 0xff)
          return false;
        byte = (unsigned char)value;
        after = q;
        return true;
      };
      auto number = [&](size_t& p)
      {
        int n = 0;
        while (p < raw.size() && isdigit((unsigned char)raw[p]))
          n = n * 10 + (raw[p++] - '0');
        return n;
      };
      // a width or precision: digits, or an argument's index in braces
      auto amount = [&](size_t& p, int& value, size_t& arg) -> bool
      {
        if (p < raw.size() && isdigit((unsigned char)raw[p]))
        {
          value = number(p);
          return true;
        }
        if (p >= raw.size() || raw[p] != '{')
          return false;
        ++p;
        if (!index(p, arg))
          return false;
        if (p >= raw.size() || raw[p] != '}')
          return false;
        ++p;
        return true;
      };
      for (size_t k = 0; k < raw.size(); ++k)
      {
        char c = raw[k];
        if (c == '\\' && k + 1 < raw.size() && !rawLiteral)
        {
          segment += raw.substr(k, 2);
          ++k;
          continue;
        }
        if ((c == '{' || c == '}') && k + 1 < raw.size() && raw[k + 1] == c)
        {
          segment += c;
          ++k;
          continue;
        }
        if (c == '}')
        {
          unsupported = "a } that closes no field";
          return false;
        }
        if (c != '{')
        {
          segment += c;
          continue;
        }
        FmtField f;
        size_t p = k + 1;
        if (!index(p, f.arg))
          return false;
        if (p < raw.size() && raw[p] == ':' && p + 1 < raw.size() && raw[p + 1] == '%')
        {
          // (a time's fields: strftime's, to the field's }, which none of them is)
          size_t close = raw.find('}', p);
          if (close == std::string::npos)
          {
            unsupported = "the field " + raw.substr(k);
            return false;
          }
          f.chrono = raw.substr(p + 1, close - p - 1);
          p = close;
        }
        else if (p < raw.size() && raw[p] == ':')
        {
          ++p;
          auto isAlign = [](char a) { return a == '<' || a == '>' || a == '^'; };
          // (the fill before an alignment: one code point, as {fmt} reads it, its bytes as they are or escapes)
          std::string fill;
          size_t afterFill = p;
          unsigned char lead = 0;
          if (byteAt(p, afterFill, lead) && lead != '{' && lead != '}')
          {
            int length = lead < 0x80 ? 1 : (lead & 0xe0) == 0xc0 ? 2 : (lead & 0xf0) == 0xe0 ? 3 : (lead & 0xf8) == 0xf0 ? 4 : 0;
            fill = std::string(1, char(lead));
            for (int n = 1; n < length; ++n)
            {
              unsigned char continuation = 0;
              if (!byteAt(afterFill, afterFill, continuation) || (continuation & 0xc0) != 0x80)
              {
                length = 0;
                break;
              }
              fill += char(continuation);
            }
            if (length == 0 || afterFill >= raw.size() || !isAlign(raw[afterFill]))
              fill.clear();
          }
          if (!fill.empty())
          {
            f.fill = fill;
            f.align = raw[afterFill];
            p = afterFill + 1;
          }
          else if (p < raw.size() && isAlign(raw[p]))
            f.align = raw[p++];
          if (p < raw.size() && (raw[p] == '+' || raw[p] == '-' || raw[p] == ' '))
            f.sign = raw[p++];
          if (p < raw.size() && raw[p] == '#')
          {
            f.alternate = true;
            ++p;
          }
          if (p < raw.size() && raw[p] == '0')
          {
            f.zero = true;
            ++p;
          }
          if (p < raw.size() && (isdigit((unsigned char)raw[p]) || raw[p] == '{') && !amount(p, f.width, f.widthArg))
          {
            unsupported = "a width the rewrite does not read";
            return false;
          }
          if (p < raw.size() && raw[p] == '.' && !amount(++p, f.precision, f.precisionArg))
          {
            unsupported = "a precision the rewrite does not read";
            return false;
          }
          if (p < raw.size() && raw[p] == 'L')
          {
            unsupported = "the L option";
            return false;
          }
          if (p < raw.size() && raw[p] != '}')
            f.type = raw[p++];
        }
        if (p >= raw.size() || raw[p] != '}')
        {
          size_t close = raw.find('}', k);
          unsupported = "the field " + raw.substr(k, close == std::string::npos ? std::string::npos : close + 1 - k);
          return false;
        }
        if (automatic && manual)
        {
          unsupported = "automatic and numbered fields together";
          return false;
        }
        segments.push_back(segment);
        segment.clear();
        fields.push_back(f);
        k = p;
      }
      segments.push_back(segment);
      return true;
    }
    // What a field's argument is, for the piece that writes it as {fmt} did: by its literal, or by the
    // declarations (plainTypeOf); Unknown where they do not say. An enumeration's underlying type is the
    // integer it is written as (int32_t where the enumeration names none, as C++ chooses for its values).
    enum class FmtKind
    {
      Unknown,
      Signed,
      Unsigned,
      Floating,
      Text,
      Bool,
      Char,
      Enumeration,
      Class, // (its appendTo writes it: OpenTTD's StrongType and PoolID need one, where fmt wrote their base())
      Pointer, // a void pointer, or fmt::ptr(p): std::pointer(p), 0x and its digits, as fmt writes a pointer
      Join,    // fmt::join(range, separator): std::join(range, separator)
      Time     // fmt::gmtime(t), whose chrono fields are std::utcTime(t, pattern)
    };
    FmtKind fmtKindOfType(Type* type, std::string& underlying, int depth = 0)
    {
      while (type && (type->kind == NodeKind::ConstType || type->kind == NodeKind::LRefType || type->kind == NodeKind::RRefType))
        type = type->kind == NodeKind::ConstType ? static_cast<ConstType*>(type)->inner
             : type->kind == NodeKind::LRefType  ? static_cast<LRefType*>(type)->referenced
                                                 : static_cast<RRefType*>(type)->referenced;
      if (!type || depth > 8)
        return FmtKind::Unknown;
      if (type->kind == NodeKind::BuiltinType)
      {
        auto* b = static_cast<BuiltinType*>(type);
        bool isUnsigned = b->isUnsigned || b->keyword == Kw::unsigned_;
        switch (b->keyword)
        {
          case Kw::bool_: return FmtKind::Bool;
          case Kw::char_: return b->isUnsigned ? FmtKind::Unsigned : b->isSigned ? FmtKind::Signed : FmtKind::Char;
          case Kw::float_:
          case Kw::double_: return b->longCount ? FmtKind::Unknown : FmtKind::Floating;
          case Kw::short_:
          case Kw::int_:
          case Kw::long_:
          case Kw::unsigned_:
          case Kw::signed_: return isUnsigned ? FmtKind::Unsigned : FmtKind::Signed;
          default: return FmtKind::Unknown;
        }
      }
      if (type->kind == NodeKind::PointerType)
      {
        Type* pointee = static_cast<PointerType*>(type)->pointee;
        while (pointee && pointee->kind == NodeKind::ConstType)
          pointee = static_cast<ConstType*>(pointee)->inner;
        bool charPointer = pointee && pointee->kind == NodeKind::BuiltinType && static_cast<BuiltinType*>(pointee)->keyword == Kw::char_ &&
                           !static_cast<BuiltinType*>(pointee)->isUnsigned && !static_cast<BuiltinType*>(pointee)->isSigned;
        // (a void pointer fmt writes as 0x and its digits; any other pointer it formats only through fmt::ptr)
        bool voidPointer = pointee && pointee->kind == NodeKind::BuiltinType && static_cast<BuiltinType*>(pointee)->keyword == Kw::void_;
        return charPointer ? FmtKind::Text : voidPointer ? FmtKind::Pointer : FmtKind::Unknown;
      }
      if (type->kind != NodeKind::NamedType)
        return FmtKind::Unknown;
      if (isStdStringType(type))
        return FmtKind::Text;
      auto* named = static_cast<NamedType*>(type);
      const QualifiedName& name = named->name;
      for (const NamePart& part : name.parts)
        if (part.symbol == UINT32_MAX)
          return FmtKind::Unknown;
      if (name.parts.size() == 2 && symbols.name(name.parts[0].symbol) == "std" && symbols.name(name.parts[1].symbol) == "string_view")
        return FmtKind::Text;
      std::string exact = exactIntegerName(type);
      if (!exact.empty() && exact != "char")
        return exact[0] == 'u' || exact == "size_t" ? FmtKind::Unsigned : FmtKind::Signed;
      Decl* d = named->resolved;
      // (glibc's sys/types.h names, which OpenTTD's code uses on Unix and the conversion does not read)
      if (!d && name.parts.size() == 1)
      {
        std::string_view n = symbols.name(name.parts[0].symbol);
        if (n == "uint" || n == "ushort" || n == "ulong")
          return FmtKind::Unsigned;
      }
      if (d && d->kind == NodeKind::UsingAliasDecl)
        return fmtKindOfType(static_cast<UsingAliasDecl*>(d)->type, underlying, depth + 1);
      if (d && d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef))
        return fmtKindOfType(static_cast<VariableDecl*>(d)->type, underlying, depth + 1);
      if (d && d->kind == NodeKind::EnumDecl)
        return fmtKindOfEnum(static_cast<EnumDecl*>(d), underlying, depth + 1);
      return d && d->kind == NodeKind::ClassDecl ? FmtKind::Class : FmtKind::Unknown;
    }
    FmtKind fmtKindOfEnum(EnumDecl* e, std::string& underlying, int depth)
    {
      Type* written = e->underlying;
      if (!written)
      {
        underlying = "int32_t";
        return FmtKind::Enumeration;
      }
      std::string inner;
      FmtKind kind = fmtKindOfType(written, inner, depth + 1);
      if (kind != FmtKind::Signed && kind != FmtKind::Unsigned)
        return FmtKind::Unknown;
      underlying = exactIntegerName(written);
      // (`unsigned char`, `signed char`: fmt's integers, which exactIntegerName leaves unnamed)
      Type* plain = written;
      while (plain && plain->kind == NodeKind::ConstType)
        plain = static_cast<ConstType*>(plain)->inner;
      if (underlying.empty() && plain && plain->kind == NodeKind::BuiltinType && static_cast<BuiltinType*>(plain)->keyword == Kw::char_)
        underlying = kind == FmtKind::Unsigned ? "uint8_t" : "int8_t";
      return underlying.empty() ? FmtKind::Unknown : FmtKind::Enumeration;
    }
    // The class a type names (through aliases and typedefs), or null.
    ClassDecl* fmtClassOf(Type* type, int depth = 0)
    {
      while (type && (type->kind == NodeKind::ConstType || type->kind == NodeKind::LRefType || type->kind == NodeKind::RRefType))
        type = type->kind == NodeKind::ConstType ? static_cast<ConstType*>(type)->inner
             : type->kind == NodeKind::LRefType  ? static_cast<LRefType*>(type)->referenced
                                                 : static_cast<RRefType*>(type)->referenced;
      if (!type || type->kind != NodeKind::NamedType || depth > 8)
        return nullptr;
      Decl* d = static_cast<NamedType*>(type)->resolved;
      if (d && d->kind == NodeKind::UsingAliasDecl)
        return fmtClassOf(static_cast<UsingAliasDecl*>(d)->type, depth + 1);
      if (d && d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef))
        return fmtClassOf(static_cast<VariableDecl*>(d)->type, depth + 1);
      return d && d->kind == NodeKind::ClassDecl ? static_cast<ClassDecl*>(d) : nullptr;
    }
    // A class's data member named symbol, its bases' too: its declared type; or, function, the return type of its
    // member functions of that name where they all return the same type.
    Type* fmtMemberOf(ClassDecl* c, uint32_t symbol, bool function, int depth = 0)
    {
      if (!c || depth > 8)
        return nullptr;
      Type* found = nullptr;
      int functions = 0;
      for (Decl* m : c->members)
        if (!function && m->kind == NodeKind::VariableDecl && !(m->flags & DF_Typedef) && static_cast<VariableDecl*>(m)->name.parts.size() == 1 &&
            static_cast<VariableDecl*>(m)->name.parts[0].symbol == symbol)
          return static_cast<VariableDecl*>(m)->type;
        else if (function && m->kind == NodeKind::FunctionDecl && static_cast<FunctionDecl*>(m)->name.parts.size() == 1 &&
                 static_cast<FunctionDecl*>(m)->name.parts[0].symbol == symbol && static_cast<FunctionDecl*>(m)->returnType)
        {
          Type* r = static_cast<FunctionDecl*>(m)->returnType;
          std::string a, b;
          if (functions++ && (fmtKindOfType(found, a) != fmtKindOfType(r, b) || a != b))
            return nullptr;
          found = r;
        }
      if (found)
        return found;
      for (const ClassDecl::Base& base : c->bases)
        if (Type* t = fmtMemberOf(fmtClassOf(base.type), symbol, function, depth + 1))
          return t;
      return nullptr;
    }
    // The type of a member the parse left unresolved (`news.type`, `v->owner`, `this->index`, `c->GetName()`): by the
    // class of its object's declared type (owner's for `this`).
    Type* fmtMemberType(MemberExpr* m, bool function, Decl* owner)
    {
      if (m->member.parts.size() != 1 || m->member.parts[0].symbol == UINT32_MAX || m->member.parts[0].special || m->member.parts[0].hasTemplateArgs)
        return nullptr;
      Expr* base = m->base;
      while (base && base->kind == NodeKind::ParenExpr)
        base = static_cast<ParenExpr*>(base)->inner;
      if (!base)
        return nullptr;
      ClassDecl* c = nullptr;
      if (base->kind == NodeKind::ThisExpr)
        c = owner && owner->kind == NodeKind::ClassDecl ? static_cast<ClassDecl*>(owner) : nullptr;
      else
      {
        Type* type = fmtTypeOf(base, owner);
        while (type && (type->kind == NodeKind::ConstType || type->kind == NodeKind::LRefType || type->kind == NodeKind::RRefType))
          type = type->kind == NodeKind::ConstType ? static_cast<ConstType*>(type)->inner
               : type->kind == NodeKind::LRefType  ? static_cast<LRefType*>(type)->referenced
                                                   : static_cast<RRefType*>(type)->referenced;
        if (m->op == P::Arrow)
          type = type && type->kind == NodeKind::PointerType ? static_cast<PointerType*>(type)->pointee : nullptr;
        else if (m->op != P::Dot)
          return nullptr;
        c = fmtClassOf(type);
      }
      return fmtMemberOf(c, m->member.parts[0].symbol, function);
    }
    // A type without its const and references.
    static Type* fmtPlain(Type* type)
    {
      while (type && (type->kind == NodeKind::ConstType || type->kind == NodeKind::LRefType || type->kind == NodeKind::RRefType))
        type = type->kind == NodeKind::ConstType ? static_cast<ConstType*>(type)->inner
             : type->kind == NodeKind::LRefType  ? static_cast<LRefType*>(type)->referenced
                                                 : static_cast<RRefType*>(type)->referenced;
      return type;
    }
    // The types an instance of a class template or an alias template binds its parameters to, by name: each an argument
    // as written where the instance is (outer's bindings read it).
    struct FmtBindings
    {
      const FmtBindings* outer = nullptr;
      std::vector<std::pair<uint32_t, Type*>> types;
    };
    // A type the bindings name (a parameter's name: the argument bound to it, read where that is written: in).
    Type* fmtBound(Type* type, const FmtBindings*& in)
    {
      for (int depth = 0; depth < 8; ++depth)
      {
        type = fmtPlain(type);
        if (!type || !in || type->kind != NodeKind::NamedType || static_cast<NamedType*>(type)->name.parts.size() != 1 ||
            static_cast<NamedType*>(type)->name.parts[0].hasTemplateArgs)
          return type;
        uint32_t symbol = static_cast<NamedType*>(type)->name.parts[0].symbol;
        Type* bound = nullptr;
        for (const auto& [parameter, argument] : in->types)
          if (parameter == symbol)
            bound = argument;
        if (!bound)
          return type;
        type = bound;
        in = in->outer;
      }
      return nullptr;
    }
    // The element of the std sequence (array, vector, deque, span) a type is or derives from, through the arguments of
    // class templates and alias templates: OpenTTD's `EnumIndexArray<Severity, Facility, Facility::End> _debug_level`, an
    // alias of `EnumClassIndexContainer<std::array<T, to_underlying(N)>, Index>`, which derives from its parameter
    // Container, is a std::array of Severity. (plainTypeOf reads a std container named or a base written so, its
    // element a parameter's name there, which names no type where the element is printed.)
    Type* fmtSequenceElement(Type* type, const FmtBindings* in, int depth)
    {
      type = fmtBound(type, in);
      if (!type || type->kind != NodeKind::NamedType || static_cast<NamedType*>(type)->name.empty() || depth > 8)
        return nullptr;
      auto* named = static_cast<NamedType*>(type);
      const QualifiedName& name = named->name;
      if (name.parts.size() == 2 && name.parts[0].symbol != UINT32_MAX && name.parts[1].symbol != UINT32_MAX &&
          symbols.name(name.parts[0].symbol) == "std")
      {
        std::string_view kind = symbols.name(name.parts[1].symbol);
        if (kind != "array" && kind != "vector" && kind != "deque" && kind != "span")
          return nullptr;
        return fmtBound(stdTemplateArg(named, 0), in);
      }
      Decl* d = named->resolved;
      if (!d)
        return nullptr;
      FmtBindings own;
      own.outer = in;
      const NamePart& written = name.last();
      for (size_t k = 0; written.hasTemplateArgs && k < d->templateParams.size() && k < written.templateArgs.size(); ++k)
      {
        Node* argument = written.templateArgs[k];
        if (d->templateParams[k]->kind == NodeKind::TemplateParamDecl && argument && argument->kind <= NodeKind::PackType)
          own.types.push_back({static_cast<TemplateParamDecl*>(d->templateParams[k])->name, static_cast<Type*>(argument)});
      }
      if (d->kind == NodeKind::UsingAliasDecl)
        return fmtSequenceElement(static_cast<UsingAliasDecl*>(d)->type, &own, depth + 1);
      if (d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef))
        return fmtSequenceElement(static_cast<VariableDecl*>(d)->type, &own, depth + 1);
      if (d->kind == NodeKind::ClassDecl)
        for (const ClassDecl::Base& b : static_cast<ClassDecl*>(d)->bases)
          if (Type* element = fmtSequenceElement(b.type, &own, depth + 1))
            return element;
      return nullptr;
    }
    // The member function whose value {fmt}'s formatter of a class writes through that value's own formatter, for a type
    // that names such a class (through aliases and alias templates): the function after which convertToKpp's pass writes
    // the class's appendTo (fmtTextMembers: OpenTTD's ConvertibleThroughBase types, `parent::format(t.base(), ctx)`), its
    // value's kind in kind and underlying, of the function's type or of the argument the instance gives the class's
    // parameter that type is (`StrongType::Typedef<uint32_t, ...>`'s base() of TBaseType). Empty, kind and underlying as
    // they were, for any other type.
    std::string fmtThroughMember(Type* type, const FmtBindings* in, FmtKind& kind, std::string& underlying, int depth = 0)
    {
      type = fmtBound(type, in);
      if (!fmtTextMembers || !type || type->kind != NodeKind::NamedType || static_cast<NamedType*>(type)->name.empty() || depth > 8)
        return std::string();
      auto* named = static_cast<NamedType*>(type);
      Decl* d = named->resolved;
      if (!d)
        return std::string();
      FmtBindings own;
      own.outer = in;
      const NamePart& written = named->name.last();
      for (size_t k = 0; written.hasTemplateArgs && k < d->templateParams.size() && k < written.templateArgs.size(); ++k)
      {
        Node* argument = written.templateArgs[k];
        if (d->templateParams[k]->kind == NodeKind::TemplateParamDecl && argument && argument->kind <= NodeKind::PackType)
          own.types.push_back({static_cast<TemplateParamDecl*>(d->templateParams[k])->name, static_cast<Type*>(argument)});
      }
      if (d->kind == NodeKind::UsingAliasDecl)
        return fmtThroughMember(static_cast<UsingAliasDecl*>(d)->type, &own, kind, underlying, depth + 1);
      if (d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef))
        return fmtThroughMember(static_cast<VariableDecl*>(d)->type, &own, kind, underlying, depth + 1);
      Decl* definition = d->kind == NodeKind::ClassDecl ? global.definitionOf(d) : nullptr;
      if (!definition || definition->kind != NodeKind::ClassDecl)
        return std::string();
      auto* c = static_cast<ClassDecl*>(definition);
      for (Decl* m : c->members)
      {
        if (m->kind != NodeKind::FunctionDecl || !fmtTextMembers->count(m))
          continue;
        auto* f = static_cast<FunctionDecl*>(m);
        Type* value = f->returnType;
        int parameter = -1;
        if (fmtNumberOrParameter(f->returnType, c, symbols, &parameter) && parameter >= 0)
        {
          Node* argument = written.hasTemplateArgs && size_t(parameter) < written.templateArgs.size() ? written.templateArgs[parameter] : nullptr;
          const FmtBindings* at = in;
          value = argument && argument->kind <= NodeKind::PackType ? fmtBound(static_cast<Type*>(argument), at) : nullptr;
        }
        std::string valueUnderlying;
        kind = fmtTextType(f->returnType, symbols) ? FmtKind::Text : fmtKindOfType(value, valueUnderlying);
        underlying = valueUnderlying;
        return std::string(symbols.name(f->name.last().symbol));
      }
      return std::string();
    }
    // An expression's declared type, as plainTypeOf, and a member's or a member call's the parse left unresolved (a
    // member named bare, `num_steps`, owner's).
    Type* fmtTypeOf(Expr* e, Decl* owner, int depth = 0)
    {
      while (e && e->kind == NodeKind::ParenExpr)
        e = static_cast<ParenExpr*>(e)->inner;
      if (!e || depth > 8)
        return nullptr;
      if (e->kind == NodeKind::IndexExpr)
        if (Type* type = fmtSequenceElement(fmtTypeOf(static_cast<IndexExpr*>(e)->base, owner, depth + 1), nullptr, 0))
          return type;
      if (Type* type = plainTypeOf(e))
        return type;
      // A range-for's variable over a pointer's container (`for (auto &it : *_changed_storage_arrays)`, OpenTTD's
      // newgrf_storage.cpp): the container's element (typeOfDecl reads the element of an iterator's `*it` only).
      if (e->kind == NodeKind::NameExpr)
        if (auto it = rangeForRanges.find(static_cast<NameExpr*>(e)->resolved); it != rangeForRanges.end())
        {
          Expr* range = it->second;
          while (range && range->kind == NodeKind::ParenExpr)
            range = static_cast<ParenExpr*>(range)->inner;
          if (range && range->kind == NodeKind::UnaryExpr && !static_cast<UnaryExpr*>(range)->isKeyword &&
              P(static_cast<UnaryExpr*>(range)->op) == P::Star)
            if (Type* pointer = fmtPlain(fmtTypeOf(static_cast<UnaryExpr*>(range)->operand, owner, depth + 1));
                pointer && pointer->kind == NodeKind::PointerType)
            {
              SeenType container;
              container.type = static_cast<PointerType*>(pointer)->pointee;
              SeenType element = elementOf(container);
              if (element.type)
                return element.type;
            }
        }
      if (e->kind == NodeKind::NameExpr && !static_cast<NameExpr*>(e)->resolved && owner && owner->kind == NodeKind::ClassDecl)
      {
        const QualifiedName& name = static_cast<NameExpr*>(e)->name;
        if (name.parts.size() == 1 && !name.global && name.parts[0].symbol != UINT32_MAX && !name.parts[0].special)
          return fmtMemberOf(static_cast<ClassDecl*>(owner), name.parts[0].symbol, false);
      }
      if (e->kind == NodeKind::MemberExpr && !static_cast<MemberExpr*>(e)->resolved)
        return fmtMemberType(static_cast<MemberExpr*>(e), false, owner);
      if (e->kind == NodeKind::CallExpr && static_cast<CallExpr*>(e)->callee->kind == NodeKind::MemberExpr &&
          !static_cast<MemberExpr*>(static_cast<CallExpr*>(e)->callee)->resolved)
        return fmtMemberType(static_cast<MemberExpr*>(static_cast<CallExpr*>(e)->callee), true, owner);
      return nullptr;
    }
    FmtKind fmtKindOf(Expr* e, Decl* owner, std::string& underlying)
    {
      while (e && e->kind == NodeKind::ParenExpr)
        e = static_cast<ParenExpr*>(e)->inner;
      if (!e)
        return FmtKind::Unknown;
      if (e->kind == NodeKind::LiteralExpr)
      {
        auto* literal = static_cast<LiteralExpr*>(e);
        if (literal->literalKind == TokenKind::String)
          return FmtKind::Text;
        if (literal->literalKind == TokenKind::Keyword)
          return literal->keyword == Kw::true_ || literal->keyword == Kw::false_ ? FmtKind::Bool : FmtKind::Unknown;
        return fmtKindOfLiteral(std::string(spelling(literal->token)));
      }
      if (e->kind == NodeKind::ConditionalExpr && static_cast<ConditionalExpr*>(e)->then)
      {
        auto* conditional = static_cast<ConditionalExpr*>(e);
        std::string a, b;
        FmtKind then = fmtKindOf(conditional->then, owner, a), otherwise = fmtKindOf(conditional->else_, owner, b);
        if (then == otherwise && a == b && (then == FmtKind::Text || then == FmtKind::Char || then == FmtKind::Bool))
          return then;
        return FmtKind::Unknown;
      }
      // An enumerator (`CanalFeature::End`, OpenTTD's `NUM_AIRPORTS_PER_GRF`): its enumeration's, a number.
      if (Decl* named = e->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(e)->resolved : nullptr;
          named && named->kind == NodeKind::EnumeratorDecl && named->parent && named->parent->kind == NodeKind::EnumDecl)
        return fmtKindOfEnum(static_cast<EnumDecl*>(named->parent), underlying, 0);
      // std::min, std::max or std::clamp, its arguments' one type deduced (OpenTTD's console_cmds.cpp's
      // `std::max(ZoomLevel::Min, _settings_client.gui.zoom_min)`): the kind of the arguments whose kind is known, where
      // they agree.
      if (e->kind == NodeKind::CallExpr && static_cast<CallExpr*>(e)->callee->kind == NodeKind::NameExpr)
      {
        auto* call = static_cast<CallExpr*>(e);
        const QualifiedName& name = static_cast<NameExpr*>(call->callee)->name;
        std::string_view function = name.parts.size() == 2 && name.parts[0].symbol != UINT32_MAX && name.parts[1].symbol != UINT32_MAX &&
                                            symbols.name(name.parts[0].symbol) == "std" && !name.parts[1].hasTemplateArgs
                                        ? symbols.name(name.parts[1].symbol)
                                        : std::string_view();
        if (function == "min" || function == "max" || function == "clamp")
        {
          FmtKind kind = FmtKind::Unknown;
          for (Expr* a : call->args)
          {
            std::string u;
            FmtKind k = fmtKindOf(a, owner, u);
            if (k == FmtKind::Unknown)
              continue;
            if (kind != FmtKind::Unknown && (k != kind || u != underlying))
              return FmtKind::Unknown;
            kind = k;
            underlying = u;
          }
          return kind;
        }
      }
      return fmtKindOfType(fmtTypeOf(e, owner), underlying);
    }
    // fmtKindOf, and where member is given and the value is of a class whose formatter writes a member's value
    // (fmtThroughMember), that member's name in it and the value's kind.
    FmtKind fmtKindOrMember(Expr* e, Decl* owner, std::string& underlying, std::string* member)
    {
      FmtKind kind = fmtKindOf(e, owner, underlying);
      if (kind == FmtKind::Class && member)
        *member = fmtThroughMember(fmtTypeOf(e, owner), nullptr, kind, underlying);
      return kind;
    }
    // A literal's kind by its spelling (a macro expansion's text, where there are no expressions): a number's, a
    // character's, a string's; Unknown for anything else.
    static FmtKind fmtKindOfLiteral(const std::string& text)
    {
      if (text.empty())
        return FmtKind::Unknown;
      if (text.front() == '"' || (text.size() > 1 && text[0] == 'R' && text[1] == '"'))
        return text.back() == '"' ? FmtKind::Text : FmtKind::Unknown;
      if (text.front() == '\'')
        return text.size() >= 3 && text.back() == '\'' ? FmtKind::Char : FmtKind::Unknown;
      if (text == "true" || text == "false")
        return FmtKind::Bool;
      if (!isdigit((unsigned char)text[0]))
        return FmtKind::Unknown;
      for (char c : text)
        if (!isalnum((unsigned char)c) && c != '.' && c != '\'' && c != '+' && c != '-')
          return FmtKind::Unknown;
      bool hex = text.size() > 1 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X');
      if (!hex && (text.find('.') != std::string::npos || text.find_first_of("eE") != std::string::npos))
        return FmtKind::Floating;
      std::string suffix;
      for (size_t k = text.size(); k > 0 && isalpha((unsigned char)text[k - 1]) && !(hex && isxdigit((unsigned char)text[k - 1])); --k)
        suffix.insert(suffix.begin(), char(tolower((unsigned char)text[k - 1])));
      return suffix.find('u') != std::string::npos ? FmtKind::Unsigned : FmtKind::Signed;
    }
    // The fields a rewrite writes otherwise than {fmt} did, each kind counted in the conversion report.
    struct FmtFieldCounts
    {
      int unknown = 0, bits = 0, binaryBits = 0, enumerations = 0, floating = 0, members = 0, joins = 0, pointers = 0, times = 0, codePoints = 0,
          columns = 0;

      void note(const FmtField& f, FmtKind kind, const std::string& member)
      {
        members += !member.empty();
        unknown += kind == FmtKind::Unknown && (!f.type || f.type == 'd');
        bits += (f.type == 'x' || f.type == 'X' || f.type == 'o') && (kind == FmtKind::Signed || kind == FmtKind::Unknown);
        binaryBits += (f.type == 'b' || f.type == 'B') && (kind == FmtKind::Signed || kind == FmtKind::Unknown);
        enumerations += kind == FmtKind::Enumeration;
        floating += kind == FmtKind::Floating && !f.type && f.precision < 0 && f.precisionArg == SIZE_MAX;
        joins += kind == FmtKind::Join;
        pointers += kind == FmtKind::Pointer;
        times += kind == FmtKind::Time;
        codePoints += (kind == FmtKind::Text || f.type == 's') && (f.precision >= 0 || f.precisionArg != SIZE_MAX);
        columns += (f.width >= 0 || f.widthArg != SIZE_MAX) && !(f.zero && !f.align) &&
                   (kind == FmtKind::Text || kind == FmtKind::Unknown || kind == FmtKind::Class);
      }
    };
    void countFmtFields(const FmtFieldCounts& fields)
    {
      if (fields.unknown && fmtEnumerationsFormatter)
        counts.add("fmt fields of a value whose type the converter does not know written fmtText(x) (an enumeration's number, as the program's "
                   "formatter for enumerations writes it)",
                   fields.unknown);
      else if (fields.unknown)
        counts.add("fmt {} of a value whose type the converter does not know written as it is (an enumeration's name where fmt wrote its number)",
                   fields.unknown);
      if (fields.bits)
        counts.add("fmt {:x} of a signed value or one of unknown type written hex(x) (a negative one's bits, where fmt wrote -ff)", fields.bits);
      if (fields.enumerations)
        counts.add("fmt fields of an enumeration written its number, as OpenTTD's formatter does (u8(x))", fields.enumerations);
      if (fields.floating)
        counts.add("fmt {} of a floating value written as it is (the library's shortest text, positional to 1e16, where fmt chose the shorter form)",
                   fields.floating);
      if (fields.members)
        counts.add("fmt fields with options of a class whose formatter writes a member's value written that value's (`{:x}` of a TileIndex: "
                   "hex(tile.base()))",
                   fields.members);
      if (fields.binaryBits)
        counts.add("fmt {:b} of a signed value or one of unknown type written binary(x) (a negative one's bits, where fmt wrote -101)", fields.binaryBits);
      if (fields.joins)
        counts.add("fmt::join(range, separator) written std::join(range, separator)", fields.joins);
      if (fields.pointers)
        counts.add("fmt fields of a pointer (fmt::ptr(p), a void pointer) written std::pointer(p): 0x and its digits, as fmt writes them", fields.pointers);
      if (fields.times)
        counts.add("fmt fields of a time's fields of fmt::gmtime(t) written std::utcTime(t, pattern)", fields.times);
      if (fields.codePoints)
        counts.add(convertFmtVersion >= 12
                     ? "fmt fields of a text's precision written std::columns(text, n): that many display columns, as fmt 12 counts them"
                     : "fmt fields of a text's precision written std::codePoints(text, n): that many code points, as fmt 11 counts them",
                   fields.codePoints);
      if (fields.columns)
        counts.add("fmt fields of a text's width written std::alignLeftColumns or alignRightColumns: display columns, as fmt counts them",
                   fields.columns);
    }
    // Whether a field's options are more than a class's text writes: a presentation type, the 0 option, a sign, #, a
    // precision, or a width without an alignment (a number's is to the right, a class's text's unknown). Such a field of
    // a class whose formatter writes a member's value is that value's (fmtThroughMember); any other is the class's text,
    // its appendTo.
    static bool fmtValueOptions(const FmtField& f)
    {
      return f.type || f.zero || f.sign || f.alternate || f.precision >= 0 || f.precisionArg != SIZE_MAX ||
             (!f.align && (f.width >= 0 || f.widthArg != SIZE_MAX));
    }
    // Whether an argument's text is a postfix expression, which a member call may follow as it is: names joined by `.`,
    // `->` and `::`, calls and indexes after them (`tile`, `ci->client_playas`, `TimerGameEconomy::date`,
    // `GetTile(t).index`); anything else goes in parentheses before the call (`(TileIndex)tile`, `*p`, `a + b`).
    static bool fmtPostfix(const std::string& text)
    {
      bool operand = false; // (what is read so far ends with an operand)
      for (size_t k = 0; k < text.size();)
      {
        char c = text[k];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
          ++k;
        else if (isIdentChar(c))
        {
          if (operand)
            return false;
          while (k < text.size() && isIdentChar(text[k]))
            ++k;
          operand = true;
        }
        else if (c == '.' || text.compare(k, 2, "->") == 0 || text.compare(k, 2, "::") == 0)
        {
          // (`::` also before the first name)
          if (!operand && !(c == ':' && text.find_first_not_of(" \t\r\n") == k))
            return false;
          k += c == '.' ? 1 : 2;
          operand = false;
        }
        else if ((c == '(' || c == '[') && operand)
        {
          // (a call's or an index's brackets, to the one that closes them, past literals' contents)
          int depth = 0;
          for (; k < text.size(); ++k)
          {
            char d = text[k];
            if (size_t literal = quotedEnd(text, k); literal != std::string::npos)
              k = literal - 1;
            else if (d == '(' || d == '[')
              ++depth;
            else if ((d == ')' || d == ']') && --depth == 0)
              break;
          }
          if (k >= text.size())
            return false;
          ++k;
        }
        else
          return false;
      }
      return operand;
    }
    // A text field's precision as the program's {fmt} cuts the text (--convert-fmt-version): {fmt} 11 and before to that
    // many code points (std::codePoints), 12 and after to that many display columns (std::columns: a wide character
    // two). Unknown, it is not written: the two differ where the text has a wide character.
    static bool fmtTextPrecision(std::string& value, const std::string& precision, std::string& unsupported)
    {
      if (convertFmtVersion == 0)
      {
        unsupported = "a text's precision, which {fmt} 11 counts in code points and 12 in display columns (--convert-fmt-version)";
        return false;
      }
      value = std::string(convertFmtVersion >= 12 ? "std::columns(" : "std::codePoints(") + value + ", " + precision + ")";
      return true;
    }
    // The piece that writes a field's argument as {fmt} did: its text, with \x01 where the value goes, \x02 the width
    // argument's and \x03 the precision argument's; prefix a literal piece before it (`{:#x}`'s 0x). False where no
    // piece writes it (unsupported names it). member: the member function whose value the field is, of kind (a class
    // whose formatter writes it, fmtThroughMember), called on the argument as it is where postfix, else in parentheses.
    // enumerationsText: the program has a formatter of every enumeration (fmtEnumerationsFormatter), and a value of
    // unknown type is fmtText(value), its number where it is an enumeration. joinElements: a fmt::join's makePiece, which
    // writes each element as {fmt} did (fmtJoinElements; empty where each element is its own piece).
    static bool fmtPiece(const FmtField& f, FmtKind kind, const std::string& underlying, const std::string& member, bool postfix,
                         bool enumerationsText, std::string& piece, std::string& prefix, std::string& unsupported,
                         const std::string& joinElements = std::string())
    {
      bool options = f.width >= 0 || f.widthArg != SIZE_MAX || f.precision >= 0 || f.precisionArg != SIZE_MAX || f.align || f.sign || f.alternate ||
                     f.zero;
      // A time's fields (`{:%Y-%m-%d %H:%M:%S}` of fmt::gmtime(t), whose t the argument is now): std::utcTime(t, pattern),
      // the fields std::UtcPattern takes and characters a C string writes as they are.
      if (!f.chrono.empty() || kind == FmtKind::Time)
      {
        if (kind != FmtKind::Time || f.chrono.empty())
        {
          unsupported = kind != FmtKind::Time ? "a time's fields of a value that is no fmt::gmtime(t)" : "a fmt::gmtime(t) without a time's fields";
          return false;
        }
        for (size_t k = 0; k < f.chrono.size(); ++k)
        {
          char c = f.chrono[k];
          if (c == '%' && (k + 1 >= f.chrono.size() || !strchr("YmdHMSFT%", f.chrono[k + 1])))
          {
            unsupported = "the time's field %" + f.chrono.substr(k + 1, 1);
            return false;
          }
          if (c == '"' || c == '\\' || (unsigned char)c < 0x20 || (unsigned char)c >= 0x80)
          {
            unsupported = "a time's fields with a character a C string escapes";
            return false;
          }
          k += c == '%';
        }
        piece = "std::utcTime(\x01, \"" + f.chrono + "\")";
        return true;
      }
      // fmt::join(range, separator), and a pointer (fmt::ptr(p), a void pointer): the library's pieces of them, which
      // write what fmt writes; the options of a join's field apply to each element, which no piece here does.
      if (kind == FmtKind::Join || kind == FmtKind::Pointer)
      {
        if (options || (f.type && !(kind == FmtKind::Pointer && f.type == 'p')))
        {
          unsupported = kind == FmtKind::Join ? "options on a fmt::join, which apply to each element" : "options on a pointer";
          return false;
        }
        piece = kind == FmtKind::Join ? "std::join(\x01" + (joinElements.empty() ? std::string() : ", " + joinElements) + ")" : "std::pointer(\x01)";
        return true;
      }
      std::string value = "\x01";
      if (!member.empty())
        value = (postfix ? value : "(" + value + ")") + "." + member + "()";
      else if (kind == FmtKind::Unknown && enumerationsText)
        value = "fmtText(" + value + ")";
      std::string width = f.widthArg != SIZE_MAX ? std::string("\x02") : f.width >= 0 ? std::to_string(f.width) : std::string();
      std::string precision = f.precisionArg != SIZE_MAX ? std::string("\x03") : f.precision >= 0 ? std::to_string(f.precision) : std::string();
      if (kind == FmtKind::Enumeration)
      {
        value = underlying + "(" + value + ")";
        kind = underlying[0] == 'u' || underlying == "size_t" ? FmtKind::Unsigned : FmtKind::Signed;
      }
      // (a char with an integer presentation type is its number as an unsigned char, as fmt writes it: `{:02X}` of
      // '\xC3' is C3, `{:d}` of it 195)
      if (kind == FmtKind::Char && f.type && strchr("dxXo", f.type))
      {
        value = "uint8_t(" + value + ")";
        kind = FmtKind::Unsigned;
      }
      // (a class's text is its appendTo's, whose alignment fmt's formatter for it chose: unknown here)
      bool known = kind != FmtKind::Unknown && kind != FmtKind::Class;
      // (fmt takes the 0 option on a number only: a value of unknown type with it is one)
      bool number = kind == FmtKind::Signed || kind == FmtKind::Unsigned || kind == FmtKind::Floating || (!known && f.zero && !f.align);
      std::string type = f.type ? std::string("{:") + f.type + "}" : std::string();
      switch (f.type)
      {
        case 0:
          if (!precision.empty())
          {
            // (a floating value's precision is %g's; a text's cuts it as the program's fmt does: fmtTextPrecision)
            if (kind == FmtKind::Text)
            {
              if (!fmtTextPrecision(value, precision, unsupported))
                return false;
              break;
            }
            if (kind != FmtKind::Floating)
            {
              unsupported = known ? "a precision on a value that is no floating one or text" : "a precision on a value of unknown type";
              return false;
            }
            value = "std::significant(" + value + ", " + precision + ")";
          }
          break;
        case 'd':
          if (kind == FmtKind::Bool || kind == FmtKind::Floating || kind == FmtKind::Text)
          {
            unsupported = "{:d} of a value that is no integer";
            return false;
          }
          number = true, known = true;
          break;
        case 'x':
        case 'X':
        case 'o':
        case 'b':
        case 'B':
        {
          if (known && kind != FmtKind::Signed && kind != FmtKind::Unsigned)
          {
            unsupported = type + " of a value that is no integer";
            return false;
          }
          if (f.alternate && f.type == 'o')
          {
            unsupported = "{:#o}";
            return false;
          }
          value = (f.type == 'x' ? "std::hex(" : f.type == 'X' ? "std::hexUpper(" : f.type == 'o' ? "std::octal(" : "std::binary(") + value;
          // (zeros before the digits: the digits' count, the width less a 0x before them; with an alignment fmt
          // ignores the 0)
          if (f.zero && !f.align && !width.empty())
          {
            value += ", " + (f.alternate ? (f.width >= 0 ? std::to_string(std::max(f.width - 2, 0)) : width + " - 2") : width);
            width.clear();
          }
          value += ")";
          if (f.alternate)
            prefix = std::string("0") + f.type;
          number = true, known = true;
          break;
        }
        case 'c':
          if (kind == FmtKind::Text || kind == FmtKind::Floating || kind == FmtKind::Bool || !precision.empty() || !width.empty())
          {
            unsupported = "{:c} of a value that is no integer or character, or with a width";
            return false;
          }
          if (kind != FmtKind::Char)
            value = "char(" + value + ")";
          number = false, known = true;
          break;
        case 's':
          if (known && kind != FmtKind::Text && kind != FmtKind::Bool)
          {
            unsupported = "{:s} of a value that is no text";
            return false;
          }
          // (a text's precision cuts it as the program's fmt does, fmtTextPrecision; `s` says the value is a text)
          if (!precision.empty())
          {
            if (kind == FmtKind::Bool)
            {
              unsupported = "a precision on a bool";
              return false;
            }
            if (!fmtTextPrecision(value, precision, unsupported))
              return false;
          }
          number = false, known = true;
          break;
        case 'f':
        case 'e':
        case 'g':
        {
          if (known && kind != FmtKind::Floating)
          {
            unsupported = type + " of a value that is no floating one";
            return false;
          }
          std::string digits = precision.empty() ? std::string("6") : precision == "0" && f.type == 'g' ? std::string("1") : precision;
          value = (f.type == 'f' ? "std::fixed(" : f.type == 'e' ? "std::scientific(" : "std::significant(") + value + ", " + digits + ")";
          number = true, known = true;
          break;
        }
        default: unsupported = type; return false;
      }
      if (f.sign == ' ' || (f.sign == '+' && !number))
      {
        unsupported = f.sign == ' ' ? "the space sign option" : "the + sign option on a value that is no number";
        return false;
      }
      if (f.sign == '+')
        value = "std::withSign(" + value + ")";
      if (f.alternate && f.type != 'x' && f.type != 'X' && f.type != 'b' && f.type != 'B')
      {
        unsupported = "the # option" + (type.empty() ? std::string() : " with " + type);
        return false;
      }
      if (!width.empty())
      {
        if (f.align == '^')
        {
          unsupported = "a centered field";
          return false;
        }
        if (!prefix.empty())
        {
          unsupported = "a width around a 0x";
          return false;
        }
        // (`0`: zeros after the sign, numbers only; no alignment: a number to the right, anything else to the left)
        bool zeros = f.zero && !f.align;
        if (zeros || (!f.align && !known))
        {
          if (!number)
          {
            unsupported = zeros ? "the 0 option on a value that is no number" : "a width on a value of unknown type";
            return false;
          }
        }
        // (a fill of one byte a char, of several (a code point's UTF-8, XR scouting's figure space `{:\xe2\x80\x87>3}`) the
        // text of escapes that alignRightColumns takes; escapes for any byte but a printable one)
        std::string fill;
        if (f.fill != " ")
        {
          auto escaped = [](unsigned char b, char quote)
          {
            if (b >= 0x20 && b < 0x7f)
              return std::string(b == (unsigned char)quote || b == '\\' ? "\\" : "") + char(b);
            char octal[8];
            snprintf(octal, sizeof octal, "\\%03o", unsigned(b));
            return std::string(octal);
          };
          if (f.fill.size() == 1)
            fill = ", '" + escaped((unsigned char)f.fill[0], '\'') + "'";
          else
          {
            fill = ", \"";
            for (unsigned char b : f.fill)
            {
              char hex[8];
              snprintf(hex, sizeof hex, "\\x%02x", unsigned(b));
              fill += hex;
            }
            fill += "\"";
          }
        }
        // (fmt counts a field's width in display columns, a wide character two: alignRightColumns, where printf's
        // alignRight counts bytes; a number's, a bool's, a char's, an enumeration's number's, a pointer's and a time's
        // text are as many columns as bytes)
        bool ascii = kind == FmtKind::Signed || kind == FmtKind::Unsigned || kind == FmtKind::Floating || kind == FmtKind::Bool ||
                     kind == FmtKind::Char || kind == FmtKind::Enumeration || kind == FmtKind::Pointer || kind == FmtKind::Time;
        std::string columns = ascii && f.fill.size() == 1 ? "" : "Columns";
        if (zeros)
          value = "std::zeroPadded(" + value + ", " + width + ")";
        else if (f.align == '<' || (!f.align && !number))
          value = "std::alignLeft" + columns + "(" + value + ", " + width + fill + ")";
        else
          value = "std::alignRight" + columns + "(" + value + ", " + width + fill + ")";
      }
      piece = value;
      return true;
    }
    // The fmt function an argument is a whole call of, whose piece the library has: join (fmt::join(range, separator)), ptr
    // (fmt::ptr(p)) or gmtime (fmt::gmtime(t), whose time's fields a field writes), its arguments' text in inner; empty for
    // any other text (an expansion's).
    static std::string fmtCallOfText(const std::string& text, std::string& inner)
    {
      size_t k = text.find_first_not_of(" \t\r\n");
      auto word = [&](std::string_view w)
      {
        if (k == std::string::npos || text.compare(k, w.size(), w) != 0)
          return false;
        k = text.find_first_not_of(" \t\r\n", k + w.size());
        return true;
      };
      word("::");
      if (!word("fmt") || !word("::") || k == std::string::npos)
        return std::string();
      size_t nameEnd = k;
      while (nameEnd < text.size() && isIdentChar(text[nameEnd]))
        ++nameEnd;
      std::string name = text.substr(k, nameEnd - k);
      k = text.find_first_not_of(" \t\r\n", nameEnd);
      if ((name != "join" && name != "ptr" && name != "gmtime") || k == std::string::npos || text[k] != '(')
        return std::string();
      size_t close = closingParen(text, k);
      if (close == std::string::npos || text.find_first_not_of(" \t\r\n", close + 1) != std::string::npos)
        return std::string();
      inner = text.substr(k + 1, close - k - 1);
      return name;
    }
    // fmtCallOfText's, of an argument's tokens [first, end): open and close are its parentheses.
    std::string fmtCallOfTokens(uint32_t first, uint32_t end, uint32_t& open, uint32_t& close) const
    {
      if (first < end && toks[first].is(P::ColonColon))
        ++first;
      if (end < first + 5 || spelling(first) != "fmt" || !toks[first + 1].is(P::ColonColon) || !toks[first + 3].is(P::LParen))
        return std::string();
      std::string name(spelling(first + 2));
      if (name != "join" && name != "ptr" && name != "gmtime")
        return std::string();
      open = first + 3;
      close = closingParenToken(open);
      return close == end - 1 ? name : std::string();
    }
    static FmtKind fmtKindOfCall(const std::string& name)
    {
      return name == "join" ? FmtKind::Join : name == "ptr" ? FmtKind::Pointer : name == "gmtime" ? FmtKind::Time : FmtKind::Unknown;
    }
    // The makePiece of a fmt::join(range, separator)'s std::join, which writes each element as {fmt} wrote it, as a `{}`
    // field of it (fmtPiece): `[](const auto& x) { return i32(x); }` of an enumeration (its number, as the program's
    // formatter or format_as gave {fmt} one, where std::join writes an enumeration's name), the member's value of a class
    // whose formatter writes one, fmtText(x) of an element of unknown type where the program has the formatter of every
    // enumeration; empty where each element is its own piece. The element's kind is of the std sequence, set or list the
    // range is, Unknown for any other range, for fmt::join(first, last, separator) and where there is no expression (join
    // null: a macro's expansion); it is counted as a field's (fields).
    std::string fmtJoinElements(Expr* join, Decl* owner, FmtFieldCounts& fields)
    {
      std::string underlying, member;
      FmtKind kind = FmtKind::Unknown;
      if (isFmtCall(join, "join", 2))
      {
        Type* range = fmtPlain(fmtTypeOf(static_cast<CallExpr*>(join)->args[0], owner));
        Type* element = fmtSequenceElement(range, nullptr, 0);
        if (!element && range && range->kind == NodeKind::NamedType && static_cast<NamedType*>(range)->name.parts.size() == 2)
        {
          const QualifiedName& name = static_cast<NamedType*>(range)->name;
          static const std::set<std::string_view> others = {"set", "multiset", "unordered_set", "unordered_multiset", "list", "forward_list",
                                                            "initializer_list"};
          if (name.parts[0].symbol != UINT32_MAX && name.parts[1].symbol != UINT32_MAX && symbols.name(name.parts[0].symbol) == "std" &&
              others.count(symbols.name(name.parts[1].symbol)))
            element = stdTemplateArg(static_cast<NamedType*>(range), 0);
        }
        if (element)
        {
          kind = fmtKindOfType(element, underlying);
          if (kind == FmtKind::Class)
            member = fmtThroughMember(element, nullptr, kind, underlying);
        }
      }
      FmtField each;
      std::string piece, prefix, unsupported;
      if (!fmtPiece(each, kind, underlying, member, true, fmtEnumerationsFormatter != nullptr, piece, prefix, unsupported) || !prefix.empty() ||
          std::count(piece.begin(), piece.end(), '\x01') != 1 || piece.find_first_of("\x02\x03") != std::string::npos)
        piece = "\x01";
      fields.note(each, kind, member);
      if (piece == "\x01")
        return std::string();
      piece.replace(piece.find('\x01'), 1, "x");
      return "[](const auto& x) { return " + piece + "; }";
    }
    // Whether an argument's text may be read twice, by two fields: a name, a member of one, a literal, `this`, a cast
    // of one (`(TileIndex)tile`), a condition choosing between them (`suspendable ? "@" : ""`); no call, index,
    // assignment or increment.
    static bool fmtRereadable(const std::string& text)
    {
      if (text.empty())
        return false;
      if (fmtKindOfLiteral(text) != FmtKind::Unknown)
        return true;
      for (size_t k = 0; k < text.size(); ++k)
      {
        char c = text[k];
        if (c == '"' || c == '\'')
        {
          // (a literal's text, to its closing quote; a raw one is none of these)
          if (c == '"' && k > 0 && text[k - 1] == 'R')
            return false;
          for (++k; k < text.size() && text[k] != c; ++k)
            k += text[k] == '\\';
          if (k >= text.size())
            return false;
          continue;
        }
        if (isIdentChar(c) || c == '.' || c == ' ' || c == ')' || c == '*' || c == '?' || c == ':')
          continue;
        if (c == '-' && k + 1 < text.size() && text[k + 1] == '>')
        {
          ++k;
          continue;
        }
        // (a parenthesis that groups or casts, not a call's)
        size_t before = k == 0 ? std::string::npos : text.find_last_not_of(' ', k - 1);
        if (c == '(' && (before == std::string::npos || !(isIdentChar(text[before]) || text[before] == ')' || text[before] == ']')))
          continue;
        return false;
      }
      return true;
    }
    // A field's pieces put together: the literal before it, its prefix, the piece with its arguments' texts.
    // Text-level: the arguments are their texts (a macro's expansion).
    static std::string fmtFill(const std::string& piece, const std::vector<std::string>& texts, const FmtField& f)
    {
      std::string out;
      for (char c : piece)
        if (c == '\x01')
          out += texts[f.arg];
        else if (c == '\x02')
          out += texts[f.widthArg];
        else if (c == '\x03')
          out += texts[f.precisionArg];
        else
          out += c;
      return out;
    }
    // A raw literal's text as an ordinary literal's (escaped), for a format whose literals mix the two
    // (gpu_profile_report.hh's `",\n" R"({{"name":"{}",...}})"`); an octal escape, which takes at most three digits,
    // for any other control character.
    static std::string fmtRawAsEscaped(const std::string& text)
    {
      std::string out;
      for (char c : text)
        if (c == '\\' || c == '"')
          out += std::string("\\") + c;
        else if (c == '\n')
          out += "\\n";
        else if (c == '\t')
          out += "\\t";
        else if (c == '\r')
          out += "\\r";
        else if ((unsigned char)c < 0x20 || c == 0x7f)
        {
          char octal[8];
          snprintf(octal, sizeof octal, "\\%03o", (unsigned)(unsigned char)c);
          out += octal;
        }
        else
          out += c;
      return out;
    }
    // The literals of a format's text (a macro's expansion): its raw text, and whether it is raw literals of one
    // delimiter (rawLiterals, their count); raw literals beside ordinary ones, or of several delimiters, are written as
    // ordinary ones (fmtRawAsEscaped). False for anything else (a name, a call: chosen at run time).
    static bool fmtLiteralText(const std::string& f, std::string& raw, std::string& rawDelimiter, int& rawLiterals)
    {
      raw.clear();
      rawDelimiter.clear();
      rawLiterals = 0;
      // each literal's text, and the delimiter of a raw one
      std::vector<std::pair<std::string, std::optional<std::string>>> literals;
      for (size_t q = 0; q < f.size();)
      {
        if (isspace((unsigned char)f[q]))
        {
          ++q;
          continue;
        }
        if (f[q] == 'R' && q + 1 < f.size() && f[q + 1] == '"')
        {
          size_t o = f.find('(', q + 2);
          if (o == std::string::npos)
            return false;
          std::string delimiter = f.substr(q + 2, o - q - 2);
          size_t close = f.find(")" + delimiter + "\"", o);
          if (close == std::string::npos)
            return false;
          literals.push_back({f.substr(o + 1, close - o - 1), delimiter});
          q = close + delimiter.size() + 2;
          continue;
        }
        if (f[q] != '"')
          return false;
        size_t e = q + 1;
        while (e < f.size() && f[e] != '"')
          e += f[e] == '\\' ? 2 : 1;
        if (e >= f.size())
          return false;
        literals.push_back({f.substr(q + 1, e - q - 1), std::nullopt});
        q = e + 1;
      }
      if (literals.empty())
        return false;
      bool oneRaw = true;
      for (const auto& [text, delimiter] : literals)
        oneRaw = oneRaw && delimiter && delimiter == literals[0].second;
      for (const auto& [text, delimiter] : literals)
        raw += oneRaw || !delimiter ? text : fmtRawAsEscaped(text);
      if (oneRaw)
      {
        rawDelimiter = *literals[0].second;
        rawLiterals = (int)literals.size();
      }
      return true;
    }
    // FMT_STRING(x)'s x, where the text is that call; the text itself otherwise.
    static std::string withoutFmtString(const std::string& text)
    {
      if (text.compare(0, 10, "FMT_STRING") != 0)
        return text;
      size_t open = text.find_first_not_of(" \t", 10);
      if (open == std::string::npos || text[open] != '(' || closingParen(text, open) != text.size() - 1)
        return text;
      std::string inner = text.substr(open + 1, text.size() - open - 2);
      size_t b = inner.find_first_not_of(" \t\r\n"), e = inner.find_last_not_of(" \t\r\n");
      return b == std::string::npos ? std::string() : inner.substr(b, e - b + 1);
    }
    // The arguments of the macro use being expanded, by their written text: what each is, for an expansion's
    // {fmt} call (rewriteFmtText), from the parse of the use (macroArgumentExprs).
    std::map<std::string, std::pair<Expr*, Decl*>> fmtMacroArguments;
    // a macro-like call's argument, by its first token's offset, and the class its code is in
    std::unordered_map<uint32_t, std::pair<Expr*, Decl*>> macroArgumentExprs;
    void noteMacroArguments(CallExpr* call, Decl* owner)
    {
      if (call->callee->kind != NodeKind::NameExpr || static_cast<NameExpr*>(call->callee)->resolved)
        return;
      for (Expr* arg : call->args)
        if (uint32_t first = arg ? cFirstToken(arg) : UINT32_MAX; first < toks.size())
          macroArgumentExprs[toks[first].offset] = {arg, owner};
    }
    // The rewritten texts of the macro use being expanded: a call of the program's format functions in one was written
    // where it is (rewriteFmtCall, fmtOwnCallsByTokens, an inner use's expansion), and rewriteFmtText leaves it.
    std::vector<std::string> fmtMacroArgumentTexts;
    // Sets fmtMacroArguments for a use's arguments, [begin, end) offsets and their rewritten texts.
    void noteFmtMacroArguments(const std::vector<std::pair<uint32_t, uint32_t>>& ranges, const std::vector<std::string>& texts)
    {
      fmtMacroArguments.clear();
      fmtMacroArgumentTexts = texts;
      for (size_t k = 0; k < ranges.size() && k < texts.size(); ++k)
      {
        auto found = macroArgumentExprs.find(ranges[k].first);
        if (found == macroArgumentExprs.end())
          continue;
        const std::string& t = texts[k];
        size_t b = t.find_first_not_of(" \t\r\n"), e = t.find_last_not_of(" \t\r\n");
        if (b != std::string::npos)
          fmtMacroArguments[t.substr(b, e - b + 1)] = found->second;
      }
    }
    // The rewrite in a macro's expansion (OpenTTD's Debug: `DebugPrint(facility, severity, fmt::format(
    // FMT_STRING("..."), ...))`), where there are no expressions: each argument's kind by its literal, or by the
    // use's argument of that text (fmtMacroArguments).
    std::string rewriteFmtText(const std::string& t, int depth = 0)
    {
      // (fmt's calls, and the program's format functions' (fmtFormatFunctions), whose name stays)
      bool any = t.find("fmt::") != std::string::npos;
      if (fmtFormatFunctionNames)
        for (const auto& [own, qualified] : *fmtFormatFunctionNames)
          any = any || t.find(own) != std::string::npos;
      if (in.c || depth > 8 || !any)
        return t;
      // a literal's end from its opening quote (raw ones too)
      auto literalEnd = [&](size_t q) -> size_t
      {
        if (t[q] == 'R')
          return q + 1 < t.size() ? rawStringEnd(t, q + 1) : std::string::npos;
        size_t e = q + 1;
        while (e < t.size() && t[e] != t[q])
          e += t[e] == '\\' ? 2 : 1;
        return e < t.size() ? e + 1 : std::string::npos;
      };
      std::string out;
      for (size_t i = 0; i < t.size();)
      {
        char c = t[i];
        // (a comment as written: its words are no calls, and a quote in it opens no literal)
        if (size_t end = commentEnd(t, i); end != std::string::npos)
        {
          out.append(t, i, end - i);
          i = end;
          continue;
        }
        if (c == '"' || (c == '\'' && !isDigitSeparator(t, i)) || (c == 'R' && i + 1 < t.size() && t[i + 1] == '"' && !(i > 0 && isIdentChar(t[i - 1]))))
        {
          size_t e = literalEnd(i);
          if (e == std::string::npos)
            return t;
          out += t.substr(i, e - i);
          i = e;
          continue;
        }
        bool boundary = !(i > 0 && (isIdentChar(t[i - 1]) || t[i - 1] == ':' || t[i - 1] == '.' || t[i - 1] == '>'));
        bool start = boundary && t.compare(i, 5, "fmt::") == 0;
        std::string word, ownName;
        const std::pair<size_t, size_t>* own = nullptr;
        if (start)
        {
          size_t j = i + 5;
          while (j < t.size() && isIdentChar(t[j]))
            ++j;
          word = t.substr(i + 5, j - i - 5);
        }
        else if (boundary && fmtFormatFunctions && fmtFormatFunctionNames && (isalpha((unsigned char)c) || c == '_'))
        {
          size_t j = i;
          while (j < t.size() && isIdentChar(t[j]))
            ++j;
          if (auto byName = fmtFormatFunctionNames->find(std::string_view(t).substr(i, j - i)); byName != fmtFormatFunctionNames->end())
            if (auto found = fmtFormatFunctions->find(byName->second); found != fmtFormatFunctions->end() && found->second.first != SIZE_MAX)
            {
              own = &found->second;
              ownName = byName->first;
            }
          if (!own)
          {
            // (another name: as it is, whole)
            out += t.substr(i, j - i);
            i = j;
            continue;
          }
        }
        size_t open = start ? i + 5 + word.size() : own ? i + ownName.size() : 0;
        while ((start || own) && open < t.size() && t[open] == ' ')
          ++open;
        if ((!start && !own) || (start && word != "format" && word != "print" && word != "println" && word != "format_to" && word != "format_to_n") ||
            open >= t.size() || t[open] != '(')
        {
          out += c;
          ++i;
          continue;
        }
        size_t close = closingParen(t, open);
        if (close == std::string::npos)
          return t;
        if (own)
        {
          // (a call a use's argument brought, written already: as it is)
          std::string_view call = std::string_view(t).substr(i, close + 1 - i);
          bool written = false;
          for (const std::string& a : fmtMacroArgumentTexts)
            written = written || a.find(call) != std::string::npos;
          if (written)
          {
            out += call;
            i = close + 1;
            continue;
          }
        }
        // the arguments, at depth 0 of the call, each rewritten inside first
        std::vector<std::string> texts;
        size_t argStart = open + 1;
        int nest = 0;
        for (size_t k = open + 1; k < close; ++k)
        {
          char d = t[k];
          if (size_t end = commentEnd(t, k); end != std::string::npos)
            k = std::min(end, close) - 1; // (a comment: no commas, no literals)
          else if (d == '"' || (d == '\'' && !isDigitSeparator(t, k)) || (d == 'R' && k + 1 < t.size() && t[k + 1] == '"' && !isIdentChar(t[k - 1])))
          {
            size_t e = literalEnd(k);
            if (e == std::string::npos || e > close)
              return t;
            k = e - 1;
          }
          else if (d == '(' || d == '[' || d == '{')
            ++nest;
          else if (d == ')' || d == ']' || d == '}')
            --nest;
          else if (d == ',' && nest == 0)
          {
            texts.push_back(t.substr(argStart, k - argStart));
            argStart = k + 1;
          }
        }
        texts.push_back(t.substr(argStart, close - argStart));
        for (std::string& a : texts)
        {
          size_t b = a.find_first_not_of(" \t\r\n"), e = a.find_last_not_of(" \t\r\n");
          a = b == std::string::npos ? std::string() : rewriteFmtText(a.substr(b, e - b + 1), depth + 1);
        }
        // (a program's function given fewer values than it takes: another overload's call, IConsolePrint's of a string)
        bool another = own && texts.size() < own->first + 1 + own->second;
        std::string rewritten = another ? std::string() : own ? rewriteFmtCallText(word, texts, out, t, close, ownName, own->first)
                                                              : rewriteFmtCallText(word, texts, out, t, close);
        if (rewritten.empty())
        {
          // (as it was; a program's call with its format behind fmt::runtime, an error in kpp, as fmtBreakFormat writes it)
          rewritten = (own ? ownName : "fmt::" + word) + "(";
          for (size_t a = 0; a < texts.size(); ++a)
            rewritten += (a ? ", " : "") + (own && !another && a == own->first ? "fmt::runtime(" + texts[a] + ")" : texts[a]);
          rewritten += ")";
          if (own && !another)
            counts.add("calls of the program's {fmt} format functions in macro expansions left as they are, their format written fmt::runtime(format): an error");
        }
        out += rewritten;
        i = close + 1;
      }
      return out;
    }
    // One call's rewrite in an expansion's text ("" when it stays): word is format, print, format_to or format_to_n, texts its
    // arguments.
    // ownName: a program's format function's (fmtFormatFunctions), whose format is at ownFormatIndex and whose name stays.
    std::string rewriteFmtCallText(const std::string& word, const std::vector<std::string>& texts, const std::string& before, const std::string& t,
                                   size_t close, const std::string& ownName = std::string(), size_t ownFormatIndex = 0)
    {
      // (print's stream, before its format: `fmt::print(stderr, "...")`; format_to's iterator; format_to_n's and its size)
      size_t formatIndex = !ownName.empty()                                                                                      ? ownFormatIndex
                           : word == "format_to_n"                                                                               ? 2
                           : word == "format_to"                                                                                 ? 1
                           : (word == "print" || word == "println") && texts.size() >= 2 &&
                                     fmtKindOfLiteral(withoutFmtString(texts[0])) != FmtKind::Text
                               ? 1
                                                                                                                                  : 0;
      std::string left = !ownName.empty() ? "calls of the program's {fmt} format functions in macro expansions left as they are (" : "fmt calls in macro expansions left as they are (";
      if (formatIndex >= texts.size() || texts[formatIndex].empty())
        return std::string();
      if ((word == "print" || word == "println") && ownName.empty())
      {
        // (print returns nothing: only a statement's, after `;`, `{`, `}`, `)` or `:` and before `;`)
        size_t last = before.find_last_not_of(" \t\r\n"), after = t.find_first_not_of(" \t", close + 1);
        if (!((last == std::string::npos || strchr(";{}):", before[last])) && after != std::string::npos && t[after] == ';'))
        {
          counts.add("fmt::" + word + " calls in macro expansions left as they are (no statement)");
          return std::string();
        }
      }
      std::string raw, rawDelimiter;
      int rawLiterals = 0;
      if (!fmtLiteralText(withoutFmtString(texts[formatIndex]), raw, rawDelimiter, rawLiterals))
      {
        counts.add(left + "a format chosen at run time)");
        return std::string();
      }
      std::vector<std::string> segments;
      std::vector<FmtField> fields;
      size_t arguments = 0;
      std::string unsupported;
      std::vector<std::string> values(texts.begin() + formatIndex + 1, texts.end());
      if (!splitFmtFormat(raw, rawLiterals > 0, segments, fields, arguments, unsupported))
      {
        counts.add(left + unsupported + ")");
        return std::string();
      }
      if (arguments != values.size())
      {
        counts.add(left + "arguments not as many as the fields read)");
        return std::string();
      }
      // (an argument read twice is one whose text may be: `TILE: {0} (0x{0:x})`; none is left unread, as its
      // evaluation would go with it)
      std::vector<int> reads(values.size(), 0);
      for (const FmtField& f : fields)
      {
        ++reads[f.arg];
        if (f.widthArg != SIZE_MAX)
          ++reads[f.widthArg];
        if (f.precisionArg != SIZE_MAX)
          ++reads[f.precisionArg];
      }
      for (size_t a = 0; a < values.size(); ++a)
        if (reads[a] == 0 || (reads[a] > 1 && !fmtRereadable(values[a])))
        {
          counts.add(left + (reads[a] == 0 ? "an argument no field reads)" : "an argument two fields read, which is no name)"));
          return std::string();
        }
      auto literal = [&](const std::string& x)
      { return rawLiterals > 0 ? "R\"" + rawDelimiter + "(" + x + ")" + rawDelimiter + "\"" : "\"" + x + "\""; };
      std::vector<std::string> pieces;
      FmtFieldCounts fieldCounts;
      for (size_t n = 0; n < fields.size(); ++n)
      {
        const FmtField& f = fields[n];
        std::string underlying, member;
        // (fmt::join(...), fmt::ptr(...), fmt::gmtime(...): their arguments, which the piece takes)
        std::string inner, fmtCall = fmtCallOfText(values[f.arg], inner);
        if (!fmtCall.empty())
          values[f.arg] = inner;
        FmtKind kind = !fmtCall.empty() ? fmtKindOfCall(fmtCall) : fmtKindOfLiteral(values[f.arg]);
        if (kind == FmtKind::Unknown)
          if (auto found = fmtMacroArguments.find(values[f.arg]); found != fmtMacroArguments.end())
            kind = fmtKindOrMember(found->second.first, found->second.second, underlying, fmtValueOptions(f) ? &member : nullptr);
        std::string piece, prefix;
        // (a join's elements, whose type a macro's expansion does not say: fmtJoinElements)
        std::string joinElements = kind == FmtKind::Join ? fmtJoinElements(nullptr, nullptr, fieldCounts) : std::string();
        if (!fmtPiece(f, kind, underlying, member, member.empty() || fmtPostfix(values[f.arg]), fmtEnumerationsFormatter != nullptr, piece,
                      prefix, unsupported, joinElements))
        {
          counts.add(left + unsupported + ")");
          return std::string();
        }
        fieldCounts.note(f, kind, member);
        if (!segments[n].empty() || !prefix.empty())
          pieces.push_back(literal(segments[n] + prefix));
        pieces.push_back(fmtFill(piece, values, f));
      }
      if (!segments.back().empty() || pieces.empty())
        pieces.push_back(literal(segments.back()));
      std::string rewritten = !ownName.empty()        ? ownName + "("
                              : word == "format"     ? "std::toString("
                              : word == "format_to"  ? "std::formatTo("
                              : word == "format_to_n" ? "std::formatToN("
                              : word == "println"    ? "std::println("
                                                     : "std::print(";
      for (size_t a = 0; a < formatIndex; ++a)
        rewritten += texts[a] + ", ";
      for (size_t n = 0; n < pieces.size(); ++n)
        rewritten += (n ? ", " : "") + pieces[n];
      rewritten += ")";
      counts.add(!ownName.empty()        ? "calls of the program's {fmt} format functions in macro expansions written with pieces"
                 : word == "format"    ? "fmt::format calls in macro expansions written toString(pieces)"
                 : word == "format_to" ? "fmt::format_to calls in macro expansions written formatTo(iterator, pieces)"
                 : word == "format_to_n" ? "fmt::format_to_n calls in macro expansions written formatToN(iterator, n, pieces)"
                 : word == "println"   ? "fmt::println statements in macro expansions written println(pieces)"
                                       : "fmt::print statements in macro expansions written print(pieces)");
      countFmtFields(fieldCounts);
      return rewritten;
    }
    // Whether a function-like macro the file sees is its one parameter alone, so that a use of it is its argument
    // (Blender's `#define N_(msgid) msgid`, which marks a text for translation: `fmt::format(N_("..."), ...)`).
    bool identityMacro(const std::string& name) const
    {
      if (!functionMacrosSeen)
        return false;
      FunctionMacroText macro = functionMacrosSeen(name);
      if (!macro.params || !macro.body || macro.params->size() != 1)
        return false;
      const std::string& body = *macro.body;
      size_t b = body.find_first_not_of(" \t"), e = body.find_last_not_of(" \t");
      return b != std::string::npos && body.compare(b, e - b + 1, (*macro.params)[0]) == 0;
    }
    // `fmt::to_string(value)`, which is `fmt::format("{}", value)`: std::toString of the piece that writes a `{}` field
    // of the value (fmtPiece: an enumeration's number where the program's formatter writes it, a class's text, the
    // value as it is), as the call's other fields are (Blender's `fmt::to_string(int(...))` and `fmt::to_string(buf)`
    // of a memory buffer, a String in kpp).
    bool rewriteFmtToString(CallExpr* call, Decl* owner, uint32_t calleeFirst, uint32_t open)
    {
      std::vector<std::pair<uint32_t, uint32_t>> ranges = argumentRanges(open + 1);
      if (call->args.size() != 1 || ranges.size() != 1)
      {
        counts.add("fmt::to_string calls left as they are (arguments the converter does not find)");
        return false;
      }
      FmtField field;
      std::string underlying, piece, prefix, unsupported;
      FmtFieldCounts fields;
      // (`fmt::to_string(fmt::join(range, separator))`, `fmt::to_string(fmt::ptr(p))`: the piece takes the call's arguments)
      uint32_t callOpen = 0, callClose = 0;
      std::string fmtCall = fmtCallOfTokens(ranges[0].first, ranges[0].second, callOpen, callClose);
      if (fmtCall == "gmtime")
        fmtCall.clear();
      FmtKind kind = !fmtCall.empty() ? fmtKindOfCall(fmtCall) : fmtKindOrMember(call->args[0], owner, underlying, nullptr);
      std::string joinElements = kind == FmtKind::Join ? fmtJoinElements(call->args[0], owner, fields) : std::string();
      if (!fmtPiece(field, kind, underlying, std::string(), true, fmtEnumerationsFormatter != nullptr, piece, prefix, unsupported, joinElements) ||
          !prefix.empty() || std::count(piece.begin(), piece.end(), '\x01') != 1 || piece.find_first_of("\x02\x03") != std::string::npos)
      {
        counts.add("fmt::to_string calls left as they are (" + (unsupported.empty() ? std::string("a value no piece writes") : unsupported) + ")");
        return false;
      }
      replace(toks[calleeFirst].offset, endOffset(open - 1) - toks[calleeFirst].offset, "std::toString");
      if (!fmtCall.empty())
      {
        // (the call's own tokens, `fmt::join(` and its `)`: its arguments keep their own rewrites)
        size_t mark = piece.find('\x01');
        replace(toks[ranges[0].first].offset, endOffset(callOpen) - toks[ranges[0].first].offset, piece.substr(0, mark));
        replace(toks[callClose].offset, toks[callClose].length, piece.substr(mark + 1));
      }
      else if (piece != "\x01")
      {
        // (as castArgument writes its cast: the argument's last token ends with the piece's closing, a one-token
        // argument replaced whole)
        size_t mark = piece.find('\x01');
        uint32_t first = ranges[0].first, last = ranges[0].second - 1;
        if (last == first)
          replace(toks[first].offset, toks[first].length, piece.substr(0, mark) + std::string(spelling(first)) + piece.substr(mark + 1));
        else
        {
          insert(toks[first].offset, piece.substr(0, mark));
          replace(toks[last].offset, toks[last].length, std::string(spelling(last)) + piece.substr(mark + 1));
        }
      }
      fields.note(field, kind, std::string());
      counts.add("fmt::to_string calls written toString(x)");
      countFmtFields(fields);
      return true;
    }
    // fmt::runtime(text) calls whose fmt::runtime a rewrite of the call around them has dropped or read: rewriteFmtCall
    // sees a call before its arguments.
    std::set<const CallExpr*> fmtRuntimeWrappers;
    // The name of {fmt}'s that a callee is, `format` of `fmt::format` or `::fmt::format`, as the walk has it: fmt's names are
    // not declared in the conversion, so it resolves none (an `fmt::format` that it resolves is a program's own, in a
    // namespace fmt of its own: OpenImageIO's Strutil::fmt). Empty for any other name.
    std::string_view fmtCalleeWord(const Expr* callee) const
    {
      if (!callee || callee->kind != NodeKind::NameExpr || static_cast<const NameExpr*>(callee)->resolved)
        return std::string_view();
      const QualifiedName& name = static_cast<const NameExpr*>(callee)->name;
      return name.parts.size() == 2 && name.parts[0].symbol != UINT32_MAX && name.parts[1].symbol != UINT32_MAX &&
                 symbols.name(name.parts[0].symbol) == "fmt"
               ? symbols.name(name.parts[1].symbol)
               : std::string_view();
    }
    // Whether e is `fmt::WORD(...)` of that many arguments (SIZE_MAX: any): `fmt::runtime(text)`, `fmt::arg(name, value)`.
    bool isFmtCall(const Expr* e, std::string_view word, size_t arguments) const
    {
      if (!e || e->kind != NodeKind::CallExpr)
        return false;
      auto* call = static_cast<const CallExpr*>(e);
      return (arguments == SIZE_MAX || call->args.size() == arguments) && fmtCalleeWord(call->callee) == word &&
             !static_cast<const NameExpr*>(call->callee)->name.last().hasTemplateArgs;
    }
    bool isFmtRuntimeCall(const Expr* e) const { return isFmtCall(e, "runtime", 1); }
    // A run-time format's value as {fmt} wrote it, whatever its fields' options, as the pieces write a field's (fmtPiece):
    // an enumeration is its number (`u8(x)` by its underlying type, as the program's formatter or format_as gave {fmt}
    // one; the library's run-time format refuses an enumeration, as {fmt} does without them), a value of a class whose
    // formatter writes a member's value that value (`tile.base()`), and one of unknown type, where the program has a
    // formatter of every enumeration, fmtText(x); any other value as it is. [first, end): the value's tokens (a pack's
    // `args...`: each of its values, before the `...`).
    void fmtRuntimeValue(Expr* value, Decl* owner, uint32_t first, uint32_t end)
    {
      if (end > first + 1 && toks[end - 1].is(P::Ellipsis))
        --end;
      if (!value || end <= first)
        return;
      std::string underlying, member;
      FmtKind kind = fmtKindOrMember(value, owner, underlying, &member);
      uint32_t at = toks[first].offset, after = endOffset(end - 1);
      if (kind == FmtKind::Enumeration)
      {
        insert(at, underlying + "(");
        backEdits.push_back({after, 0, ")"});
        counts.add("values of run-time formats of an enumeration written its number, as the program's formatter writes it (u8(x))");
      }
      else if (!member.empty())
      {
        bool postfix = fmtPostfix(std::string(text.substr(at, after - at)));
        if (!postfix)
          insert(at, "(");
        backEdits.push_back({after, 0, std::string(postfix ? "" : ")") + "." + member + "()"});
        counts.add("values of run-time formats of a class whose formatter writes a member's value written that value");
      }
      else if (kind == FmtKind::Unknown && fmtEnumerationsFormatter)
      {
        insert(at, "fmtText(");
        backEdits.push_back({after, 0, ")"});
        counts.add("values of run-time formats whose type the converter does not know written fmtText(x) (an enumeration's number)");
      }
    }
    // A call whose format is chosen at run time is the library's run-time format (docs/stdlib/text.md, Run-time formats),
    // {fmt}'s grammar and texts, which checks the format when it runs, as {fmt} does: `fmt::format(fmt::runtime(text),
    // values...)` (Blender's translated texts, `fmt::runtime(TIP_("..."))`, whose fields a translation may reorder) is
    // `std::formatRuntime(text, values...)`, and `fmt::format_to(out, format, values...)` of a fmt::runtime_format_string
    // (the Format String node's pattern, which its user types) `std::formatRuntimeTo(out, format, values...)`. The
    // fmt::runtime around the text goes: the text converts to the StringView the call takes. A format of another type
    // (a program's own format function's, passed on) is not this call's.
    bool rewriteFmtRuntime(CallExpr* call, std::string_view word, Decl* owner, uint32_t calleeFirst, uint32_t open, size_t formatIndex,
                           const std::vector<std::pair<uint32_t, uint32_t>>& ranges)
    {
      Expr* format = call->args[formatIndex];
      bool wrapped = isFmtRuntimeCall(format), constant = !wrapped && isFmtConstantFormat(format);
      if (!wrapped && !constant && !isFmtRuntimeFormatString(fmtTypeOf(format, owner), symbols))
        return false;
      replace(toks[calleeFirst].offset, endOffset(open - 1) - toks[calleeFirst].offset, word == "format" ? "std::formatRuntime" : "std::formatRuntimeTo");
      if (wrapped)
      {
        // (`fmt::runtime(` and its `)`, the format's last token: what is inside keeps its own rewrites)
        fmtRuntimeWrappers.insert(static_cast<CallExpr*>(format));
        auto [first, end] = ranges[formatIndex];
        uint32_t paren = first;
        while (paren < end && !toks[paren].is(P::LParen))
          ++paren;
        remove(toks[first].offset, endOffset(paren) - toks[first].offset);
        remove(toks[end - 1].offset, toks[end - 1].length);
      }
      // (a named value's, fmt::arg's second argument, where rewriteFmtRuntimeName writes it)
      for (size_t v = formatIndex + 1; v < call->args.size(); ++v)
        if (!isFmtCall(call->args[v], "arg", 2))
          fmtRuntimeValue(call->args[v], owner, ranges[v].first, ranges[v].second);
      if (constant)
        counts.add(word == "format" ? "fmt::format calls whose format is a constant's name written std::formatRuntime"
                                    : "fmt::format_to calls whose format is a constant's name written std::formatRuntimeTo");
      else
        counts.add(word == "format" ? "fmt::format calls with a format chosen at run time written std::formatRuntime"
                                    : "fmt::format_to calls with a format chosen at run time written std::formatRuntimeTo");
      return true;
    }
    // {fmt}'s calls that take their values as one argument, `fmt::make_format_args(values...)`, and read their format when
    // they run: what a program's own format functions of a format that is any text pass theirs on with (OpenImageIO's
    // Strutil::fmt::format: `template <typename Str, typename... Args> std::string format(const Str& fmt, Args&&... args) {
    // return ::fmt::vformat(fmt, ::fmt::make_format_args(args...)); }`). They are the library's run-time format, as
    // rewriteFmtRuntime writes one: `fmt::vformat(format, ...)` is `std::formatRuntime(format, values...)`,
    // `fmt::vformat_to(out, format, ...)` `std::formatRuntimeTo(out, format, values...)` and `fmt::vprint(format, ...)`,
    // after a stream too, `std::print(std::formatRuntime(format, values...))`. Values made elsewhere (a function's
    // fmt::format_args parameter) or a locale before the format leave the call as it is, an error.
    bool rewriteFmtValuesCall(CallExpr* call, std::string_view word, Decl* owner, uint32_t calleeFirst, uint32_t open)
    {
      std::vector<std::pair<uint32_t, uint32_t>> ranges = argumentRanges(open + 1);
      size_t count = call->args.size(), before = word == "vformat_to" ? 1 : word == "vprint" ? count - 2 : 0;
      if (count != before + 2 || before > 1 || ranges.size() != count || !isFmtCall(call->args[count - 1], "make_format_args", SIZE_MAX))
      {
        counts.add("fmt calls left as they are (values that are no fmt::make_format_args(values...), or a locale)");
        return false;
      }
      auto* values = static_cast<CallExpr*>(call->args[count - 1]);
      auto [format, formatEnd] = ranges[before];
      auto [first, end] = ranges[count - 1];
      uint32_t paren = first;
      while (paren < end && !toks[paren].is(P::LParen))
        ++paren;
      std::vector<std::pair<uint32_t, uint32_t>> valueRanges = paren < end ? argumentRanges(paren + 1) : std::vector<std::pair<uint32_t, uint32_t>>();
      if (paren >= end || closingParenToken(paren) != end - 1 || valueRanges.size() != values->args.size())
      {
        counts.add("fmt calls left as they are (arguments the converter does not find)");
        return false;
      }
      replace(toks[calleeFirst].offset, endOffset(open - 1) - toks[calleeFirst].offset,
              word == "vformat" ? "std::formatRuntime" : word == "vformat_to" ? "std::formatRuntimeTo" : "std::print");
      // (`fmt::make_format_args(` and its `)`, with the comma before it where it has no value; a vprint's `)` closes the
      // std::formatRuntime its format begins)
      if (word == "vprint")
        insert(toks[format].offset, "std::formatRuntime(");
      uint32_t from = values->args.empty() ? endOffset(formatEnd - 1) : toks[first].offset;
      remove(from, endOffset(paren) - from);
      if (word != "vprint")
        remove(toks[end - 1].offset, toks[end - 1].length);
      for (size_t v = 0; v < valueRanges.size(); ++v)
        if (!isFmtCall(values->args[v], "arg", 2))
          fmtRuntimeValue(values->args[v], owner, valueRanges[v].first, valueRanges[v].second);
      counts.add("fmt::" + std::string(word) + " calls written " +
                 (word == "vformat" ? "std::formatRuntime" : word == "vformat_to" ? "std::formatRuntimeTo" : "std::print(std::formatRuntime(...))"));
      return true;
    }
    // A format that names a constant of a literal's text (Blender's armature.cc: `constexpr const char *format_string =
    // "unnamed.{:0>3}";` and `fmt::format(format_string, unique_index)`), which {fmt} reads when compiling, as a literal:
    // the run-time format reads the same text when it runs, and the constant stays, read (pieces in its place would
    // leave it unread).
    static bool isFmtConstantFormat(Expr* e)
    {
      while (e && e->kind == NodeKind::ParenExpr)
        e = static_cast<ParenExpr*>(e)->inner;
      if (!e || e->kind != NodeKind::NameExpr)
        return false;
      Decl* d = static_cast<NameExpr*>(e)->resolved;
      if (!d || d->kind != NodeKind::VariableDecl || !(d->flags & DF_Constexpr))
        return false;
      Expr* init = static_cast<VariableDecl*>(d)->init;
      while (init && init->kind == NodeKind::ParenExpr)
        init = static_cast<ParenExpr*>(init)->inner;
      return init && init->kind == NodeKind::LiteralExpr && static_cast<LiteralExpr*>(init)->literalKind == TokenKind::String;
    }
    // `fmt::arg(name, value)`, a run-time format's named value, is `std::namedArgument(name, value)`, its value as {fmt}
    // wrote it (fmtRuntimeValue); `fmt::runtime(text)` that a parameter of the program's of {fmt}'s run-time format takes
    // (a std::StringView: fmtRuntimeArguments) is `std::StringView(text)`. Any other fmt::runtime(text) that no call's
    // rewrite took (rewriteFmtRuntime, a literal's pieces) stays as it is, an error ('fmt' is not declared): a parameter
    // of another type would take its text as text (mesh_validate.cc's `errors.add(fmt::runtime("Edge {} is a duplicate
    // of {}"), ...)`, whose add takes a fmt::format_string, which a program's member format function stays).
    bool rewriteFmtRuntimeName(CallExpr* call, std::string_view word, Decl* owner, uint32_t calleeFirst, uint32_t open)
    {
      if (call->args.size() != (word == "arg" ? 2u : 1u) || fmtRuntimeWrappers.count(call))
        return false;
      if (word == "runtime" && !fmtRuntimeArguments.count(call))
      {
        counts.add("fmt::runtime(text) passed to no parameter of fmt::runtime_format_string left as it is: an error");
        return false;
      }
      replace(toks[calleeFirst].offset, endOffset(open - 1) - toks[calleeFirst].offset, word == "arg" ? "std::namedArgument" : "std::StringView");
      if (word == "arg")
        if (std::vector<std::pair<uint32_t, uint32_t>> ranges = argumentRanges(open + 1); ranges.size() == 2)
          fmtRuntimeValue(call->args[1], owner, ranges[1].first, ranges[1].second);
      counts.add(word == "arg" ? "fmt::arg written std::namedArgument" : "fmt::runtime(text) passed on written std::StringView(text)");
      return true;
    }
    // The rewrite of a call in code: `fmt::format(...)`, `fmt::print(...)`, or a call of one of the program's format
    // functions (fmtFormatFunctions), whose name stays: the function the callee names, by its qualified name (its first
    // declaration, which may be another overload), or the one of its name where the walk did not resolve it (fmt's
    // format_string forms in none of the program's parameters). A program's call that stays is made an error
    // (fmtBreakFormat): its format would be printed as text.
    bool rewriteFmtCall(CallExpr* call, Decl* owner)
    {
      if (in.c || call->args.empty())
        return false;
      if (call->callee->kind == NodeKind::MemberExpr)
        return rewriteFmtMemberCall(call, owner);
      if (call->callee->kind != NodeKind::NameExpr)
        return false;
      auto* callee = static_cast<NameExpr*>(call->callee);
      const QualifiedName& name = callee->name;
      if (name.empty() || name.last().symbol == UINT32_MAX)
        return false;
      uint32_t calleeFirst = firstTokenOf(call->callee), open = calleeFirst;
      while (open < toks.size() && !toks[open].is(P::LParen))
        ++open;
      // (a format function's own call that passes its format on, which convertFmtFormatFunction wrote)
      for (const auto& [passedFirst, passedLast] : fmtPassedOn)
        if (calleeFirst >= passedFirst && calleeFirst <= passedLast)
          return false;
      const std::pair<size_t, size_t>* own = nullptr;
      std::string ownName;
      if (fmtFormatFunctions && fmtFormatFunctionNames && !name.last().hasTemplateArgs)
      {
        if (auto byName = fmtFormatFunctionNames->find(symbols.name(name.last().symbol)); byName != fmtFormatFunctionNames->end())
        {
          // (a call of that name the walk saw: fmtOwnCallsByTokens leaves it)
          fmtOwnCallsWalked.insert(open);
          if (!callee->resolved || callee->resolved->kind == NodeKind::FunctionDecl)
            ownName = callee->resolved ? global.qualifiedName(callee->resolved) : byName->second;
        }
        // (a member format function's: the one the walk resolved, or in a member function's body one of its class's
        // that the name names bare)
        else if (callee->resolved && callee->resolved->kind == NodeKind::FunctionDecl && callee->resolved->parent &&
                 callee->resolved->parent->kind == NodeKind::ClassDecl)
          ownName = global.qualifiedName(callee->resolved);
        else if (!callee->resolved && name.parts.size() == 1 && !name.global && owner && owner->kind == NodeKind::ClassDecl)
          ownName = fmtMemberFormatFunction(static_cast<ClassDecl*>(owner), name.parts[0].symbol);
        if (fmtMemberFormatFunctionNames && fmtMemberFormatFunctionNames->count(symbols.name(name.last().symbol)))
          fmtOwnCallsWalked.insert(open);
        if (auto found = ownName.empty() ? fmtFormatFunctions->end() : fmtFormatFunctions->find(ownName);
            found != fmtFormatFunctions->end() && found->second.first != SIZE_MAX)
          own = &found->second;
      }
      return rewriteFmtCallOf(call, owner, calleeFirst, open, own, ownName);
    }
    // A call of a member function, `errors.add(...)`, `this->write_impl(...)`: of a format function of the class of its
    // object (owner's for `this`), its bases' too (fmtMemberFormatFunction), rewritten as rewriteFmtCall rewrites a call
    // of the program's format function.
    bool rewriteFmtMemberCall(CallExpr* call, Decl* owner)
    {
      auto* m = static_cast<MemberExpr*>(call->callee);
      if (!fmtFormatFunctions || m->member.parts.size() != 1 || m->member.global || m->member.parts[0].symbol == UINT32_MAX ||
          m->member.parts[0].special || m->member.parts[0].hasTemplateArgs || (m->op != P::Dot && m->op != P::Arrow))
        return false;
      Expr* base = m->base;
      while (base && base->kind == NodeKind::ParenExpr)
        base = static_cast<ParenExpr*>(base)->inner;
      if (!base)
        return false;
      ClassDecl* c = nullptr;
      if (base->kind == NodeKind::ThisExpr)
        c = owner && owner->kind == NodeKind::ClassDecl ? static_cast<ClassDecl*>(owner) : nullptr;
      else
      {
        Type* type = fmtPlain(fmtTypeOf(base, owner));
        if (m->op == P::Arrow)
          type = type && type->kind == NodeKind::PointerType ? static_cast<PointerType*>(type)->pointee : nullptr;
        c = fmtClassOf(type);
      }
      // (a call of a member format function's name the walk saw: fmtOwnCallsByTokens leaves it)
      if (fmtMemberFormatFunctionNames && fmtMemberFormatFunctionNames->count(symbols.name(m->member.parts[0].symbol)))
        fmtOwnCallsWalked.insert(call->token);
      std::string ownName = fmtMemberFormatFunction(c, m->member.parts[0].symbol);
      auto found = ownName.empty() ? fmtFormatFunctions->end() : fmtFormatFunctions->find(ownName);
      if (found == fmtFormatFunctions->end() || found->second.first == SIZE_MAX)
        return false;
      // (an object written without a parenthesis, `errors.add(`, `this->write_impl(`: the rewrite finds the call's `(` as
      // the first after the callee's first token)
      uint32_t calleeFirst = firstTokenOf(call->callee), open = calleeFirst;
      while (open < toks.size() && !toks[open].is(P::LParen))
        ++open;
      if (open != call->token)
      {
        // (one of the format function's: its format made an error, fmtBreakFormat; another overload's stays)
        std::vector<std::pair<uint32_t, uint32_t>> ranges = argumentRanges(call->token + 1);
        size_t formatIndex = found->second.first;
        if (ranges.size() > formatIndex && call->args.size() >= formatIndex + 1 + found->second.second &&
            !(call->args.size() == formatIndex + 1 && fmtFormatFunctionsOverloaded && fmtFormatFunctionsOverloaded->count(ownName)))
          fmtBreakFormat(call->token, ranges[formatIndex].first, ranges[formatIndex].second);
        return false;
      }
      for (const auto& [passedFirst, passedLast] : fmtPassedOn)
        if (calleeFirst >= passedFirst && calleeFirst <= passedLast)
          return false;
      return rewriteFmtCallOf(call, owner, calleeFirst, open, &found->second, ownName);
    }
    // rewriteFmtCall's rewrite of a call whose callee's first token is calleeFirst and whose `(` is open: of fmt's (a
    // NameExpr callee `fmt::...`) or of the program's format function own, by its qualified name ownName.
    bool rewriteFmtCallOf(CallExpr* call, Decl* owner, uint32_t calleeFirst, uint32_t open, const std::pair<size_t, size_t>* own,
                          const std::string& ownName)
    {
      auto* callee = call->callee->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(call->callee) : nullptr;
      std::string_view word;
      size_t formatIndex = 0;
      if (std::string_view named = fmtCalleeWord(callee); !named.empty())
      {
        word = named;
        if (word == "to_string")
          return rewriteFmtToString(call, owner, calleeFirst, open);
        if (word == "arg" || word == "runtime")
          return rewriteFmtRuntimeName(call, word, owner, calleeFirst, open);
        if (word == "vformat" || word == "vformat_to" || word == "vprint")
          return rewriteFmtValuesCall(call, word, owner, calleeFirst, open);
        if (word != "format" && word != "print" && word != "println" && word != "format_to" && word != "format_to_n")
          return false;
        // (format_to's output iterator, before its format; format_to_n's and its size)
        formatIndex = word == "format_to_n" ? 2 : word == "format_to" ? 1 : 0;
        if (call->args.size() < formatIndex + 1)
          return false;
      }
      else if (own)
      {
        // (fewer values than the function takes: another overload's call, IConsolePrint's of a string; and no value where
        // another function of the name is no format function: that one's, ErrorMessages' `add(std::string message)`)
        formatIndex = own->first;
        if (call->args.size() < formatIndex + 1 + own->second ||
            (call->args.size() == formatIndex + 1 && fmtFormatFunctionsOverloaded && fmtFormatFunctionsOverloaded->count(ownName)))
          return false;
        word = "own";
      }
      else
        return false;
      // the format: a literal, or one that a call wraps: FMT_STRING, fmt::runtime (a literal checked when it runs, which
      // kpp's pieces check when compiling) or a macro that is its argument (Blender's `N_("...")`, which marks a text for
      // translation: `#define N_(msgid) msgid`); print's after its stream
      auto literalOf = [&](Expr* e) -> Expr*
      {
        if (e && e->kind == NodeKind::CallExpr && static_cast<CallExpr*>(e)->args.size() == 1 && static_cast<CallExpr*>(e)->callee->kind == NodeKind::NameExpr)
        {
          auto* macro = static_cast<NameExpr*>(static_cast<CallExpr*>(e)->callee);
          const QualifiedName& wrapper = macro->name;
          bool known = true;
          for (const auto& part : wrapper.parts)
            known = known && part.symbol != UINT32_MAX && !part.hasTemplateArgs;
          if (!macro->resolved && known &&
              ((wrapper.parts.size() == 1 && !wrapper.global &&
                (symbols.name(wrapper.parts[0].symbol) == "FMT_STRING" || identityMacro(std::string(symbols.name(wrapper.parts[0].symbol))))) ||
               fmtCalleeWord(macro) == "runtime"))
            e = static_cast<CallExpr*>(e)->args[0];
        }
        return e && e->kind == NodeKind::LiteralExpr && static_cast<LiteralExpr*>(e)->literalKind == TokenKind::String ? e : nullptr;
      };
      if ((word == "print" || word == "println") && call->args.size() >= 2 && !literalOf(call->args[0]))
        formatIndex = 1;
      Expr* format = call->args[formatIndex];
      Expr* literal = literalOf(format);
      std::vector<std::pair<uint32_t, uint32_t>> ranges = argumentRanges(open + 1);
      if (!literal && (word == "format" || word == "format_to") && ranges.size() == call->args.size() &&
          rewriteFmtRuntime(call, word, owner, calleeFirst, open, formatIndex, ranges))
        return true;
      auto kindOf = [&](size_t value, std::string& underlying, std::string* member)
      { return fmtKindOrMember(call->args[formatIndex + 1 + value], owner, underlying, member); };
      auto joinElementsOf = [&](size_t value, FmtFieldCounts& fields) { return fmtJoinElements(call->args[formatIndex + 1 + value], owner, fields); };
      bool rewritten = literal && ranges.size() == call->args.size() &&
                       fmtRewriteInPlace(word, calleeFirst, cFirstToken(format), literal->token, format != literal, ranges, formatIndex, kindOf,
                                         joinElementsOf);
      // (the fmt::runtime around a literal the pieces read is theirs, and around the format of a call left as it is that
      // call's, an error as written: rewriteFmtRuntimeName leaves both)
      if (rewritten && format != literal && format->kind == NodeKind::CallExpr)
        fmtRuntimeWrappers.insert(static_cast<CallExpr*>(format));
      if (!rewritten && isFmtRuntimeCall(format))
        fmtRuntimeWrappers.insert(static_cast<CallExpr*>(format));
      std::string left = word == "own" ? "calls of the program's {fmt} format functions left as they are (" : "fmt calls left as they are (";
      if (!literal)
        counts.add(left + "a format chosen at run time)");
      else if (ranges.size() != call->args.size())
        counts.add(left + "arguments the converter does not find)");
      if (word == "own" && !rewritten && ranges.size() > formatIndex)
        fmtBreakFormat(open, ranges[formatIndex].first, ranges[formatIndex].second);
      return rewritten;
    }
    // A call whose fields read its arguments out of order, or one of them twice (fmtRewriteInPlace's: OpenTTD's
    // `fmt::format("{1}{0}{1}", method_name, suspendable ? "@" : "")`), written whole by applyFmtReordered: its format and
    // arguments one replacement, each argument's text where a field reads it, as a macro's expansion writes such a call
    // (rewriteFmtCallText).
    struct FmtReordered
    {
      Edit callee{0, 0, ""};                                // fmt's callee, which becomes the library's (none for a program's function)
      uint32_t begin = 0, end = 0;                          // from the format's first offset to the last argument's end
      std::vector<std::string> between;                     // the text before each argument a field reads, and after the last
      std::vector<size_t> order;                            // the argument each field reads, in the fields' order
      std::vector<std::pair<uint32_t, uint32_t>> arguments; // the arguments after the format, as offsets
      uint32_t open = 0, formatFirst = 0, formatEnd = 0;    // the call's `(`, the format's tokens [first, end) (fmtBreakFormat)
      std::string written, left;                            // the counts of the call written, and of one that stays
      FmtFieldCounts fields;
    };
    std::vector<FmtReordered> fmtReordered;
    // The calls fmtRewriteInPlace left to run() (fmtReordered), now that the rewrites inside their arguments are known: each
    // becomes one replacement, from its format to its last argument's end, which cancels the edits inside it; the
    // innermost first, as a call inside another's argument is part of that argument's text. run() calls it before it
    // writes out the uses of macros, whose arguments' texts then have these calls written. A call with such a use, or a
    // variant's (written after this), in an argument stays as it is: fmt's an error ('fmt' is not declared), a program's
    // function's with its format written fmt::runtime(format) (fmtBreakFormat), as its format would be printed as text.
    template <typename ByOffset>
    void applyFmtReordered(const ByOffset& byOffset)
    {
      std::stable_sort(fmtReordered.begin(), fmtReordered.end(),
                       [](const FmtReordered& a, const FmtReordered& b) { return a.end - a.begin < b.end - b.begin; });
      for (const FmtReordered& r : fmtReordered)
      {
        // (a use around the call writes its arguments' texts after this, with the call written in them)
        bool later = false;
        auto inside = [&](uint32_t begin, uint32_t) { later = later || (begin >= r.begin && begin < r.end); };
        for (const LocalMacroUse& use : localMacroUses)
          inside(use.begin, use.end);
        for (const ArgumentMacroUse& use : argumentMacroUses)
          inside(use.begin, use.end);
        for (const VariantUse& use : variantUses)
          inside(use.begin, use.end);
        if (later)
        {
          counts.add(r.left + "fields that read their arguments out of order, or twice, and an argument with a macro's or a variant's use)");
          if (r.callee.text.empty())
          {
            size_t backs = backEdits.size();
            fmtBreakFormat(r.open, r.formatFirst, r.formatEnd);
            edits.insert(edits.end(), backEdits.begin() + backs, backEdits.end());
            std::stable_sort(edits.begin(), edits.end(), byOffset);
          }
          continue;
        }
        std::string text = r.between[0];
        for (size_t k = 0; k < r.order.size(); ++k)
          text += applyEdits(edits, r.arguments[r.order[k]].first, r.arguments[r.order[k]].second, true) + r.between[k + 1];
        if (!r.callee.text.empty())
          edits.push_back(r.callee);
        edits.push_back({r.begin, r.end - r.begin, text});
        std::stable_sort(edits.begin(), edits.end(), byOffset);
        counts.add(r.written);
        counts.add("fmt calls whose fields read their arguments out of order, or one of them twice, written with each argument where a field reads it");
        countFmtFields(r.fields);
      }
    }
    // A call's rewrite in place (rewriteFmtCall's, fmtOwnCallsByTokens'): the arguments stay where they are, so that the
    // rewrites inside them stand (this->, renames), and the format and the commas become the literals and the pieces'
    // openings and closings. word: format and print (fmt's, whose callee from calleeFirst becomes the library's), or own
    // (a program's format function, whose name stays); formatFirst: the format argument's first token, literal its first
    // literal's, inside FMT_STRING( ) where wrapped; ranges: every argument's tokens (argumentRanges); kindOf: a value's
    // kind by its index after the format, and where asked for (member, for a field with options), the member function
    // whose value it is (fmtKindOrMember). Where the fields read the arguments out of order, or one of them twice, the
    // call is written whole in run(), once the rewrites inside its arguments are known (fmtReordered).
    bool fmtRewriteInPlace(std::string_view word, uint32_t calleeFirst, uint32_t formatFirst, uint32_t literal, bool wrapped,
                           const std::vector<std::pair<uint32_t, uint32_t>>& allRanges, size_t formatIndex,
                           const std::function<FmtKind(size_t, std::string&, std::string*)>& kindOf,
                           const std::function<std::string(size_t, FmtFieldCounts&)>& joinElementsOf = nullptr)
    {
      std::string left = word == "own" ? "calls of the program's {fmt} format functions left as they are (" : "fmt calls left as they are (";
      // the raw text of the format's literals, and of the string macros among them (OpenTTD's `NBSP "{}B"`, `LRM "] {}"`)
      std::string raw, rawDelimiter;
      int rawLiterals = 0;
      uint32_t last = literal;
      {
        std::string written;
        last = formatAt(literal, written);
        if (!fmtLiteralText(written, raw, rawDelimiter, rawLiterals))
        {
          counts.add(left + "literals the rewrite does not read)");
          return false;
        }
      }
      uint32_t formatLast = last;
      if (wrapped)
      {
        // (FMT_STRING's closing parenthesis)
        formatLast = last + 1;
        if (formatLast >= toks.size() || !toks[formatLast].is(P::RParen))
          return false;
      }
      // (the format must be the whole argument: `"..." + text` is none)
      if (formatIndex >= allRanges.size() || allRanges[formatIndex].first != formatFirst || allRanges[formatIndex].second != formatLast + 1)
      {
        counts.add(left + "literals the rewrite does not read)");
        return false;
      }
      std::vector<std::string> segments;
      std::vector<FmtField> fields;
      size_t arguments = 0;
      std::string unsupported;
      if (!splitFmtFormat(raw, rawLiterals > 0, segments, fields, arguments, unsupported))
      {
        counts.add(left + unsupported + ")");
        return false;
      }
      std::vector<std::pair<uint32_t, uint32_t>> ranges(allRanges.begin() + formatIndex + 1, allRanges.end());
      size_t values = ranges.size();
      if (arguments != values)
      {
        counts.add(left + "arguments not as many as the fields read)");
        return false;
      }
      if (word == "print" || word == "println")
      {
        // (a statement: print returns nothing)
        uint32_t closeParen = allRanges.back().second;
        if (calleeFirst == 0 ||
            !(toks[calleeFirst - 1].is(P::Semi) || toks[calleeFirst - 1].is(P::LBrace) || toks[calleeFirst - 1].is(P::RBrace) ||
              toks[calleeFirst - 1].is(P::RParen) || toks[calleeFirst - 1].is(Kw::else_) || toks[calleeFirst - 1].is(P::Colon)) ||
            !(closeParen < toks.size() && toks[closeParen].is(P::RParen) && closeParen + 1 < toks.size() && toks[closeParen + 1].is(P::Semi)))
        {
          counts.add("fmt::" + std::string(word) + " calls left as they are (no statement)");
          return false;
        }
      }
      auto literalText = [&](const std::string& s) { return rawLiterals > 0 ? "R\"" + rawDelimiter + "(" + s + ")" + rawDelimiter + "\"" : "\"" + s + "\""; };
      // The pieces as one text with the arguments' places marked (\x01 + the argument's index), which must come in
      // the arguments' order, each once.
      std::string all;
      std::vector<size_t> order;
      FmtFieldCounts fieldCounts;
      // (the arguments that are fmt::join(...), fmt::ptr(...) or fmt::gmtime(...): first, open and close tokens, whose
      // `fmt::join(` and `)` go once the call is written, the piece taking their arguments)
      std::vector<std::array<uint32_t, 3>> fmtCalls;
      for (size_t n = 0; n < fields.size(); ++n)
      {
        const FmtField& f = fields[n];
        std::string underlying, member;
        uint32_t callOpen = 0, callClose = 0;
        std::string fmtCall = fmtCallOfTokens(ranges[f.arg].first, ranges[f.arg].second, callOpen, callClose);
        if (!fmtCall.empty())
          fmtCalls.push_back({ranges[f.arg].first, callOpen, callClose});
        FmtKind kind = !fmtCall.empty() ? fmtKindOfCall(fmtCall) : kindOf(f.arg, underlying, fmtValueOptions(f) ? &member : nullptr);
        std::string argument;
        for (uint32_t t = ranges[f.arg].first; !member.empty() && t < ranges[f.arg].second; ++t)
          argument += std::string(spelling(t)) + " ";
        std::string piece, prefix;
        std::string joinElements =
          kind == FmtKind::Join ? (joinElementsOf ? joinElementsOf(f.arg, fieldCounts) : fmtJoinElements(nullptr, nullptr, fieldCounts)) : std::string();
        if (!fmtPiece(f, kind, underlying, member, member.empty() || fmtPostfix(argument), fmtEnumerationsFormatter != nullptr, piece, prefix,
                      unsupported, joinElements))
        {
          counts.add(left + unsupported + ")");
          return false;
        }
        fieldCounts.note(f, kind, member);
        if (!segments[n].empty() || !prefix.empty())
          all += (all.empty() ? "" : ", ") + literalText(segments[n] + prefix);
        all += all.empty() ? "" : ", ";
        for (char c : piece)
          if (c == '\x01' || c == '\x02' || c == '\x03')
          {
            order.push_back(c == '\x01' ? f.arg : c == '\x02' ? f.widthArg : f.precisionArg);
            all += '\x01';
          }
          else
            all += c;
      }
      if (!segments.back().empty() || fields.empty())
        all += (all.empty() ? "" : ", ") + literalText(segments.back());
      // Fields that read the arguments out of order, or one twice: every argument read, as its evaluation would go with
      // it, one read twice a text that may be (fmtRereadable).
      bool inOrder = order.size() == values;
      for (size_t k = 0; inOrder && k < order.size(); ++k)
        inOrder = order[k] == k;
      if (!inOrder)
      {
        std::vector<int> reads(values, 0);
        for (size_t a : order)
          ++reads[a];
        for (size_t a = 0; a < values; ++a)
        {
          std::string argument;
          for (uint32_t t = ranges[a].first; t < ranges[a].second; ++t)
            argument += (t == ranges[a].first ? "" : " ") + std::string(spelling(t));
          if (reads[a] == 0 || (reads[a] > 1 && !fmtRereadable(argument)))
          {
            counts.add(left + (reads[a] == 0 ? "an argument no field reads)" : "an argument two fields read, which is no name)"));
            return false;
          }
        }
      }
      for (const auto& [first, open, close] : fmtCalls)
      {
        remove(toks[first].offset, endOffset(open) - toks[first].offset);
        remove(toks[close].offset, endOffset(close) - toks[close].offset);
      }
      std::vector<std::string> between;
      for (size_t at = 0;;)
      {
        size_t mark = all.find('\x01', at);
        between.push_back(all.substr(at, mark == std::string::npos ? std::string::npos : mark - at));
        if (mark == std::string::npos)
          break;
        at = mark + 1;
      }
      uint32_t calleeLast = calleeFirst;
      while (calleeLast + 1 < toks.size() && !toks[calleeLast + 1].is(P::LParen))
        ++calleeLast;
      std::string callee = word == "own"         ? std::string()
                           : word == "format"    ? "std::toString"
                           : word == "format_to" ? "std::formatTo"
                           : word == "format_to_n" ? "std::formatToN"
                           : word == "println"   ? "std::println"
                                                 : "std::print";
      std::string written = word == "format"      ? "fmt::format calls written toString(pieces)"
                            : word == "format_to" ? "fmt::format_to calls written formatTo(iterator, pieces)"
                            : word == "format_to_n" ? "fmt::format_to_n calls written formatToN(iterator, n, pieces)"
                            : word == "print"     ? "fmt::print statements written print(pieces)"
                            : word == "println"   ? "fmt::println statements written println(pieces)"
                                                  : "calls of the program's {fmt} format functions written with pieces";
      if (!inOrder)
      {
        // (written whole once the rewrites inside the arguments are known: applyFmtReordered)
        FmtReordered r;
        if (!callee.empty())
          r.callee = {toks[calleeFirst].offset, endOffset(calleeLast) - toks[calleeFirst].offset, callee};
        r.begin = toks[formatFirst].offset;
        r.end = endOffset(ranges[values - 1].second - 1);
        r.between = between;
        r.order = order;
        for (const auto& [first, end] : ranges)
          r.arguments.push_back({toks[first].offset, endOffset(end - 1)});
        r.open = calleeLast + 1;
        r.formatFirst = formatFirst;
        r.formatEnd = allRanges[formatIndex].second;
        r.written = written;
        r.left = left;
        r.fields = fieldCounts;
        fmtReordered.push_back(std::move(r));
        return true;
      }
      else
      {
        // fmt's callee, then the format with the first piece's opening, each comma with the text between two
        // arguments, the closing after the last
        if (!callee.empty())
          replace(toks[calleeFirst].offset, endOffset(calleeLast) - toks[calleeFirst].offset, callee);
        uint32_t formatStart = toks[formatFirst].offset;
        if (values == 0)
          replace(formatStart, endOffset(formatLast) - formatStart, between[0]);
        else
        {
          replace(formatStart, toks[ranges[0].first].offset - formatStart, between[0]);
          for (size_t k = 1; k < values; ++k)
          {
            uint32_t comma = toks[ranges[k - 1].second].offset;
            replace(comma, toks[ranges[k].first].offset - comma, between[k]);
          }
          // (before the call's `)`, which a macro's rewrite may replace; then into its text)
          if (!between[values].empty())
          {
            uint32_t at = endOffset(ranges[values - 1].second - 1), paren = toks[ranges[values - 1].second].offset;
            Edit* parenRewrite = nullptr;
            for (Edit& e : edits)
              if (e.offset == paren && e.length > 0)
                parenRewrite = &e;
            if (parenRewrite && at == paren)
              parenRewrite->text = between[values] + parenRewrite->text;
            else
              backEdits.push_back({at, 0, between[values]});
          }
        }
      }
      counts.add(written);
      countFmtFields(fieldCounts);
      return true;
    }
    // The program's own format functions (OpenTTD's IConsolePrint, SlErrorCorruptFmt and format_append; Blender's
    // member functions ErrorMessages::add, FormatHandler::write_impl and FileBuffer::write_fstring): function templates
    // that take {fmt}'s format_string and pass their arguments on to fmt (`template <typename A, typename ... Args> void
    // IConsolePrint(ExtendedTextColour colour_code, fmt::format_string<A, Args...> format, A&& first_arg, Args&&...
    // other_args)`). Each takes a Text in their place and is no template (design.md 14), its body's `fmt::format(format,
    // std::forward<A>(first_arg), ...)` toString(text), its `fmt::format_to(std::back_inserter(out), ...);` and
    // `fmt::format_to(fmt::appender(out), ...);` `out << text;` and any other `fmt::format_to(it, ...)` std::formatTo(it,
    // text), and its calls of a literal format are the pieces (rewriteFmtCall). The shape: a `fmt::format_string`
    // parameter, then only forwarding references to the function's own template parameters, the last a pack; a
    // namespace's function or a class's, declared by its own name. formatIndex: that parameter's index; least: how many
    // values a call passes at least, the parameters before the pack (IConsolePrint's first_arg, which leaves a call of
    // no value to its overload of a string).
    static bool fmtFormatFunctionShape(const Decl* d, const SymbolTable& symbols, size_t& formatIndex, size_t& least)
    {
      if (!d || d->kind != NodeKind::FunctionDecl || !d->isTemplate || d->templateParams.empty())
        return false;
      auto* f = static_cast<const FunctionDecl*>(d);
      if (f->name.parts.size() != 1 || f->name.global || f->name.last().symbol == UINT32_MAX || f->name.last().special != 0 ||
          f->params.empty() || (f->parent && f->parent->kind != NodeKind::NamespaceDecl && f->parent->kind != NodeKind::ClassDecl))
        return false;
      size_t at = SIZE_MAX;
      for (size_t i = 0; i < f->params.size() && at == SIZE_MAX; ++i)
      {
        if (f->params[i]->kind != NodeKind::ParamDecl)
          return false;
        Type* t = static_cast<ParamDecl*>(f->params[i])->type;
        while (t && (t->kind == NodeKind::ConstType || t->kind == NodeKind::LRefType || t->kind == NodeKind::RRefType))
          t = t->kind == NodeKind::ConstType ? static_cast<ConstType*>(t)->inner
            : t->kind == NodeKind::LRefType  ? static_cast<LRefType*>(t)->referenced
                                             : static_cast<RRefType*>(t)->referenced;
        if (!t || t->kind != NodeKind::NamedType)
          continue;
        const QualifiedName& n = static_cast<NamedType*>(t)->name;
        if (n.parts.size() == 2 && !n.global && n.parts[0].symbol != UINT32_MAX && n.parts[1].symbol != UINT32_MAX &&
            symbols.name(n.parts[0].symbol) == "fmt" && symbols.name(n.parts[1].symbol) == "format_string")
          at = i;
      }
      if (at == SIZE_MAX || at + 1 >= f->params.size() || static_cast<ParamDecl*>(f->params[at])->name == UINT32_MAX)
        return false;
      size_t fixed = 0;
      for (size_t i = at + 1; i < f->params.size(); ++i)
      {
        if (f->params[i]->kind != NodeKind::ParamDecl)
          return false;
        auto* p = static_cast<ParamDecl*>(f->params[i]);
        bool last = i + 1 == f->params.size();
        Type* t = p->type;
        if (p->isPack != last || p->name == UINT32_MAX || !t || t->kind != NodeKind::RRefType)
          return false;
        t = static_cast<RRefType*>(t)->referenced;
        if (!t || t->kind != NodeKind::NamedType)
          return false;
        const QualifiedName& n = static_cast<NamedType*>(t)->name;
        if (n.parts.size() != 1 || n.global || n.parts[0].hasTemplateArgs || n.parts[0].symbol == UINT32_MAX)
          return false;
        bool own = false;
        for (Decl* tp : f->templateParams)
          own = own || (tp->kind == NodeKind::TemplateParamDecl && static_cast<TemplateParamDecl*>(tp)->name == n.parts[0].symbol);
        if (!own)
          return false;
        fixed += !last;
      }
      formatIndex = at;
      least = fixed;
      return true;
    }
    // The program's format functions by qualified name (convertToKpp, by fmtFormatFunctionShape): the format's index and
    // the least number of values a call passes; SIZE_MAX as the index where two declarations of one name differ. And a
    // namespace's by their own names, the qualified one (empty where two share it), which a call must name (a member
    // function's calls are found by their class: fmtMemberFormatFunction). And those whose qualified name another
    // function has, which is no format function (ErrorMessages' `void add(std::string message)`): a call of no value is
    // that one's, as C++ prefers a function that is no template where the conversions are alike.
    const std::map<std::string, std::pair<size_t, size_t>, std::less<>>* fmtFormatFunctions = nullptr;
    const std::map<std::string, std::string, std::less<>>* fmtFormatFunctionNames = nullptr;
    const std::set<std::string, std::less<>>* fmtFormatFunctionsOverloaded = nullptr;
    // A class's format functions by their own names: the format's index and the least number of values (SIZE_MAX as the
    // index where two differ), for the calls the walk does not see (fmtOwnCallsByTokens).
    const std::map<std::string, std::pair<size_t, size_t>, std::less<>>* fmtMemberFormatFunctionNames = nullptr;
    // The qualified name of a class's member format function named symbol (fmtFormatFunctions), its bases' too; empty
    // where there is none.
    std::string fmtMemberFormatFunction(ClassDecl* c, uint32_t symbol, int depth = 0)
    {
      if (!c || depth > 8 || !fmtFormatFunctions)
        return std::string();
      for (Decl* m : c->members)
        if (m->kind == NodeKind::FunctionDecl && static_cast<FunctionDecl*>(m)->name.parts.size() == 1 &&
            static_cast<FunctionDecl*>(m)->name.parts[0].symbol == symbol)
          if (std::string qualified = global.qualifiedName(m); fmtFormatFunctions->count(qualified))
            return qualified;
      for (const ClassDecl::Base& base : c->bases)
        if (std::string qualified = fmtMemberFormatFunction(fmtClassOf(base.type), symbol, depth + 1); !qualified.empty())
          return qualified;
      return std::string();
    }
    // Whether a type is {fmt}'s run-time format, `fmt::runtime_format_string<>`, const or a reference too.
    static bool isFmtRuntimeFormatString(Type* type, const SymbolTable& symbols)
    {
      type = fmtPlain(type);
      if (!type || type->kind != NodeKind::NamedType)
        return false;
      const QualifiedName& n = static_cast<NamedType*>(type)->name;
      return n.parts.size() == 2 && !n.global && n.parts[0].symbol != UINT32_MAX && n.parts[1].symbol != UINT32_MAX &&
             symbols.name(n.parts[0].symbol) == "fmt" && symbols.name(n.parts[1].symbol) == "runtime_format_string";
    }
    // A function's parameters that are {fmt}'s run-time format, a bit each (of the first 64).
    static uint64_t fmtRuntimeParameterBits(const FunctionDecl* f, const SymbolTable& symbols)
    {
      uint64_t bits = 0;
      for (size_t i = 0; i < f->params.size() && i < 64; ++i)
        if (f->params[i]->kind == NodeKind::ParamDecl && !static_cast<ParamDecl*>(f->params[i])->isPack &&
            isFmtRuntimeFormatString(static_cast<ParamDecl*>(f->params[i])->type, symbols))
          bits |= uint64_t(1) << i;
      return bits;
    }
    // The program's functions that take {fmt}'s run-time format, by their own name (convertToKpp): the parameters that are
    // one in every function of that name, member functions too (fmtRuntimeParameterBits), where any is.
    const std::map<std::string, uint64_t, std::less<>>* fmtRuntimeParameters = nullptr;
    // fmt::runtime(text) calls that a parameter of {fmt}'s run-time format takes (noteFmtRuntimeArguments), which
    // rewriteFmtRuntimeName writes std::StringView(text).
    std::set<const CallExpr*> fmtRuntimeArguments;
    // A call of the program's function by a name whose parameter is {fmt}'s run-time format in every function so named
    // (`format_with(fmt::runtime(pattern), value)`, `node.apply(fmt::runtime(pattern), value)`; fmtRuntimeParameters):
    // its fmt::runtime(text) arguments there, which are the std::StringView that parameter is. rewriteFmtCall sees a call
    // before its arguments.
    void noteFmtRuntimeArguments(const CallExpr* call)
    {
      if (in.c || !fmtRuntimeParameters || fmtRuntimeParameters->empty() || call->args.empty())
        return;
      const QualifiedName* name = call->callee->kind == NodeKind::NameExpr     ? &static_cast<const NameExpr*>(call->callee)->name
                                : call->callee->kind == NodeKind::MemberExpr ? &static_cast<const MemberExpr*>(call->callee)->member
                                                                             : nullptr;
      if (!name || name->empty() || name->last().symbol == UINT32_MAX || name->last().special)
        return;
      auto found = fmtRuntimeParameters->find(symbols.name(name->last().symbol));
      if (found == fmtRuntimeParameters->end())
        return;
      for (size_t i = 0; i < call->args.size() && i < 64; ++i)
        if ((found->second >> i & 1) && isFmtRuntimeCall(call->args[i]))
          fmtRuntimeArguments.insert(static_cast<const CallExpr*>(call->args[i]));
    }
    // The calls a format function's body passes its format on with, which it writes (convertFmtFormatFunction): their
    // first and last tokens, which the call rewrite leaves.
    std::vector<std::pair<uint32_t, uint32_t>> fmtPassedOn;
    // The parameter an argument [first, end) passes on: `x`, `std::forward<T>(x)` or `std::move(x)`, with `...` after it
    // for a pack (pack). Empty for any other argument.
    std::string_view fmtPassedParameter(uint32_t first, uint32_t end, bool& pack) const
    {
      pack = end > first && toks[end - 1].is(P::Ellipsis);
      if (pack)
        --end;
      if (end == first + 1 && toks[first].getKind() == TokenKind::Identifier)
        return spelling(first);
      if (end < first + 6 || spelling(first) != "std" || !toks[first + 1].is(P::ColonColon) || !toks[end - 1].is(P::RParen) ||
          !toks[end - 3].is(P::LParen) || toks[end - 2].getKind() != TokenKind::Identifier)
        return std::string_view();
      std::string_view word = spelling(first + 2);
      bool forward = word == "forward" && toks[first + 3].is(P::Less) && toks[end - 4].is(P::Greater);
      bool moved = word == "move" && end == first + 6;
      return forward || moved ? spelling(end - 2) : std::string_view();
    }
    // A format function's declaration or definition (fmtFormatFunctionShape): its template header goes, its format and
    // values are `std::Text text`, and the calls of its body that pass them on to fmt write the text. Anything else that
    // names them or a template parameter leaves the function as it is, with a todo: no silent fallback.
    void convertFmtFormatFunction(FunctionDecl* f, size_t formatIndex)
    {
      // (one whose calls the rewrite does not find: a namespace's of a name two of them share, or of declarations that
      // differ; a member function's calls are found by its class)
      std::string qualified = global.qualifiedName(f);
      bool member = f->parent && f->parent->kind == NodeKind::ClassDecl, known = false;
      if (fmtFormatFunctions && fmtFormatFunctionNames)
        if (auto found = fmtFormatFunctions->find(qualified); found != fmtFormatFunctions->end() && found->second.first == formatIndex)
        {
          if (member)
            known = true;
          else if (auto named = fmtFormatFunctionNames->find(symbols.name(f->name.last().symbol)); named != fmtFormatFunctionNames->end())
            known = named->second == qualified;
        }
      if (!known)
      {
        todo(toks[f->token].offset, "a {fmt} format function of a name another one has, or of declarations that differ");
        return;
      }
      // the format's parameter to the list's closing parenthesis
      uint32_t first = f->params[formatIndex]->token, close = first;
      for (int depth = 0; close < toks.size(); ++close)
        if (toks[close].is(P::LParen) || toks[close].is(P::LBracket) || toks[close].is(P::LBrace))
          ++depth;
        else if ((toks[close].is(P::RParen) || toks[close].is(P::RBracket) || toks[close].is(P::RBrace)) && depth-- == 0)
          break;
      // the template header before it
      uint32_t header = f->templateParams[0]->token;
      while (header > 0 && !toks[header].is(Kw::template_) && !toks[header].is(P::Semi) && !toks[header].is(P::RBrace))
        --header;
      uint32_t headerEnd = templateParameterEnd(f->templateParams[f->templateParams.size() - 1]->token);
      if (close >= toks.size() || close <= first || !toks[close].is(P::RParen) || f->endToken > toks.size() || !toks[header].is(Kw::template_) ||
          headerEnd == UINT32_MAX || !toks[headerEnd].is(P::Greater) || header + 1 >= toks.size() || !toks[header + 1].is(P::Less))
      {
        todo(toks[f->token].offset, "a {fmt} format function whose template header or parameters the converter cannot find");
        return;
      }
      std::string_view formatName = symbols.name(static_cast<ParamDecl*>(f->params[formatIndex])->name);
      std::vector<std::string_view> values;
      for (size_t i = formatIndex + 1; i < f->params.size(); ++i)
        values.push_back(symbols.name(static_cast<ParamDecl*>(f->params[i])->name));
      // the body's calls `fmt::format(format, values...)` and `fmt::format_to(std::back_inserter(out), format, values...);`
      struct PassedOn
      {
        uint32_t first, last;
        std::string text;
      };
      std::vector<PassedOn> passedOn;
      if (f->body)
        for (uint32_t k = f->body->token; k + 3 < f->endToken; ++k)
        {
          if (spelling(k) != "fmt" || !toks[k + 1].is(P::ColonColon) || !toks[k + 3].is(P::LParen) ||
              (k > 0 && (toks[k - 1].is(P::ColonColon) || toks[k - 1].is(P::Dot) || toks[k - 1].is(P::Arrow))))
            continue;
          std::string_view word = spelling(k + 2);
          if (word != "format" && word != "format_to")
            continue;
          std::vector<std::pair<uint32_t, uint32_t>> ranges = argumentRanges(k + 4);
          size_t skip = word == "format_to" ? 1 : 0;
          // (a call of another format, `fmt::format_to(dst, " at indices: ")`, is fmt's own: rewriteFmtCall's)
          bool pack = false;
          if (ranges.size() <= skip || fmtPassedParameter(ranges[skip].first, ranges[skip].second, pack) != formatName)
            continue;
          bool passes = ranges.size() == skip + 1 + values.size() && !pack;
          for (size_t v = 0; passes && v < values.size(); ++v)
            passes = fmtPassedParameter(ranges[skip + 1 + v].first, ranges[skip + 1 + v].second, pack) == values[v] && pack == (v + 1 == values.size());
          if (!passes)
          {
            todo(toks[k].offset, "a {fmt} format function's call of fmt that does not pass its format and values on as they are");
            return;
          }
          uint32_t last = ranges.back().second;
          std::string written = "std::toString(text)";
          if (skip)
          {
            // (a statement into a String, `std::back_inserter(out)` or `fmt::appender(out)`: `out << text`; any other
            // iterator's, std::formatTo(it, text), the iterator's text as it is written)
            uint32_t a = ranges[0].first;
            bool statement = (toks[k - 1].is(P::Semi) || toks[k - 1].is(P::LBrace) || toks[k - 1].is(P::RBrace)) && last + 1 < toks.size() &&
                             toks[last + 1].is(P::Semi);
            bool inserter = ranges[0].second == a + 6 && toks[a + 1].is(P::ColonColon) && toks[a + 3].is(P::LParen) &&
                            toks[a + 4].getKind() == TokenKind::Identifier && toks[a + 5].is(P::RParen) &&
                            ((spelling(a) == "std" && spelling(a + 2) == "back_inserter") || (spelling(a) == "fmt" && spelling(a + 2) == "appender"));
            if (statement && inserter)
              written = std::string(spelling(a + 4)) + " << text";
            else
            {
              passedOn.push_back({k, ranges[0].first - 1, "std::formatTo("});
              passedOn.push_back({ranges[0].second, last, ", text)"});
              k = last;
              continue;
            }
          }
          passedOn.push_back({k, last, written});
          k = last;
        }
      // nothing else names the format, a value or a template parameter (`x.format`, `fmt::format` are no use of them)
      std::set<std::string_view> names(values.begin(), values.end());
      names.insert(formatName);
      for (Decl* tp : f->templateParams)
        if (tp->kind == NodeKind::TemplateParamDecl && static_cast<TemplateParamDecl*>(tp)->name != UINT32_MAX)
          names.insert(symbols.name(static_cast<TemplateParamDecl*>(tp)->name));
      for (uint32_t k = headerEnd + 1; k < f->endToken; ++k)
      {
        if (k >= first && k <= close)
          continue;
        bool passed = false;
        for (const PassedOn& p : passedOn)
          passed = passed || (k >= p.first && k <= p.last);
        if (passed || toks[k].getKind() != TokenKind::Identifier || !names.count(spelling(k)) || toks[k - 1].is(P::Dot) || toks[k - 1].is(P::Arrow) ||
            toks[k - 1].is(P::ColonColon) || (k + 1 < toks.size() && toks[k + 1].is(P::ColonColon)))
          continue;
        todo(toks[k].offset, "a {fmt} format function that names its format, its values or its template parameters otherwise than passing them on to fmt");
        return;
      }
      // the header, with its line where it has one of its own
      uint32_t from = toks[header].offset, to = endOffset(headerEnd);
      size_t lineStart = text.rfind('\n', from == 0 ? 0 : from - 1);
      lineStart = lineStart == std::string_view::npos ? 0 : lineStart + 1;
      size_t next = text.find_first_not_of(" \t", to);
      if (next != std::string_view::npos && (text[next] == '\n' || text[next] == '\r') &&
          text.substr(lineStart, from - lineStart).find_first_not_of(" \t") == std::string_view::npos)
      {
        from = uint32_t(lineStart);
        to = uint32_t(text.find('\n', next) + 1);
      }
      else if (next != std::string_view::npos)
        to = uint32_t(next);
      remove(from, to - from);
      replace(toks[first].offset, endOffset(close - 1) - toks[first].offset, "std::Text text");
      for (const PassedOn& p : passedOn)
      {
        replace(toks[p.first].offset, endOffset(p.last) - toks[p.first].offset, p.text);
        fmtPassedOn.push_back({p.first, p.last});
      }
      counts.add("{fmt} format functions of the program taking a Text");
    }
    // The calls of the program's format functions the walk saw (rewriteFmtCall), by their `(`.
    std::set<uint32_t> fmtOwnCallsWalked;
    // A program format function's call that stays: its format, [first, end) of the call at open, is written
    // `fmt::runtime(format)`, an error in kpp ('fmt' is not declared), as fmt's calls left as they are are. As it is, the
    // format would be the Text's first piece, printed with its fields as text (no silent wrong answer).
    void fmtBreakFormat(uint32_t open, uint32_t first, uint32_t end)
    {
      if (end <= first || first == 0)
        return;
      uint32_t before = endOffset(first - 1), at = toks[first].offset;
      if (at > before && first - 1 >= open)
        replace(before, at - before, " fmt::runtime(");
      else
        insert(at, "fmt::runtime(");
      backEdits.push_back({endOffset(end - 1), 0, ")"});
      counts.add("calls of the program's {fmt} format functions left as they are, their format written fmt::runtime(format): an error");
      todo(at, "a call of a {fmt} format function whose format the pieces do not write");
    }
    // The calls of the program's format functions the walk did not see (code it did not walk: OpenTTD's
    // DEFINE_POOL_METHOD functions), by their tokens: a name of one, `(`, at least the values it takes, and a literal
    // format, or FMT_STRING of one, where it takes the format. The values' kinds are their literals', any other's is not
    // known (written as it is). One the pieces do not write is made an error (fmtBreakFormat).
    void fmtOwnCallsByTokens()
    {
      fmtMemberCallsByTokens();
      if (in.c || !fmtFormatFunctions || !fmtFormatFunctionNames || fmtFormatFunctionNames->empty())
        return;
      for (uint32_t k = 0; k + 1 < toks.size(); ++k)
      {
        if (toks[k].getKind() != TokenKind::Identifier || !toks[k + 1].is(P::LParen) || fmtOwnCallsWalked.count(k + 1) ||
            (k > 0 && (toks[k - 1].is(P::Dot) || toks[k - 1].is(P::Arrow))))
          continue;
        auto byName = fmtFormatFunctionNames->find(spelling(k));
        if (byName == fmtFormatFunctionNames->end())
          continue;
        auto found = fmtFormatFunctions->find(byName->second);
        if (found == fmtFormatFunctions->end() || found->second.first == SIZE_MAX)
          continue;
        // (`Scope::name(`: the function's own scope only, `std::name(` is another function)
        if (k > 1 && toks[k - 1].is(P::ColonColon) && toks[k - 2].getKind() == TokenKind::Identifier)
        {
          std::string scoped = std::string(spelling(k - 2)) + "::" + byName->first;
          const std::string& qualified = byName->second;
          if (!(qualified == scoped || (qualified.size() > scoped.size() + 2 && qualified.ends_with("::" + scoped))))
            continue;
        }
        size_t formatIndex = found->second.first;
        std::vector<std::pair<uint32_t, uint32_t>> ranges = argumentRanges(k + 2);
        if (ranges.size() < formatIndex + 1 + found->second.second || ranges.back().second >= toks.size() || !toks[ranges.back().second].is(P::RParen))
          continue;
        uint32_t first = ranges[formatIndex].first, end = ranges[formatIndex].second;
        bool wrapped = end >= first + 4 && spelling(first) == "FMT_STRING" && toks[first + 1].is(P::LParen) && toks[end - 1].is(P::RParen);
        uint32_t literal = wrapped ? first + 2 : first;
        const std::string* macro =
          toks[literal].getKind() == TokenKind::Identifier ? objectMacroUseAt(std::string(spelling(literal)), toks[literal].offset)
                                                           : nullptr;
        if (toks[literal].getKind() != TokenKind::String && !(macro && isStringLiterals(*macro)))
        {
          // (a format that is no literal, or a string macro before literals (`LRM "] {}"`): a constant; any but a
          // declaration's parameter, `fmt::format_string<Args...> format`, which convertFmtFormatFunction writes)
          bool parameter = false;
          for (uint32_t p = first; p < end; ++p)
            parameter = parameter || (toks[p].getKind() == TokenKind::Identifier && spelling(p) == "format_string");
          if (!parameter || toks[end - 1].is(P::RParen))
            fmtBreakFormat(k + 1, first, end);
          continue;
        }
        auto kindOf = [&](size_t value, std::string&, std::string*)
        {
          const auto& [from, to] = ranges[formatIndex + 1 + value];
          return to == from + 1 ? fmtKindOfLiteral(std::string(spelling(from))) : FmtKind::Unknown;
        };
        if (!fmtRewriteInPlace("own", k, first, literal, wrapped, ranges, formatIndex, kindOf))
          fmtBreakFormat(k + 1, first, end);
      }
    }
    // The calls of a name of a class's format function (fmtMemberFormatFunctionNames) that the walk did not see, whose
    // class the converter cannot tell: one whose format, where the function takes it, is a literal with a field or a
    // brace (`FMT_STRING("...")` and `fmt::runtime("...")` too) is made an error (fmtBreakFormat), as its literal would
    // be printed with its fields as text; one of no brace writes the same text either way.
    void fmtMemberCallsByTokens()
    {
      if (in.c || !fmtMemberFormatFunctionNames || fmtMemberFormatFunctionNames->empty())
        return;
      for (uint32_t k = 0; k + 1 < toks.size(); ++k)
      {
        if (toks[k].getKind() != TokenKind::Identifier || !toks[k + 1].is(P::LParen) || fmtOwnCallsWalked.count(k + 1))
          continue;
        auto found = fmtMemberFormatFunctionNames->find(spelling(k));
        if (found == fmtMemberFormatFunctionNames->end())
          continue;
        std::vector<std::pair<uint32_t, uint32_t>> ranges = argumentRanges(k + 2);
        for (size_t i = 0; i < ranges.size(); ++i)
        {
          if (found->second.first != SIZE_MAX && i != found->second.first)
            continue;
          uint32_t first = ranges[i].first, end = ranges[i].second;
          bool wrapped = end >= first + 4 && toks[first + 1].is(P::LParen) && toks[end - 1].is(P::RParen) && spelling(first) == "FMT_STRING";
          bool runtime = end >= first + 6 && spelling(first) == "fmt" && toks[first + 1].is(P::ColonColon) && spelling(first + 2) == "runtime" &&
                         toks[first + 3].is(P::LParen) && toks[end - 1].is(P::RParen);
          uint32_t literal = wrapped ? first + 2 : runtime ? first + 4 : first;
          bool braces = false;
          for (uint32_t t = literal; t < end && toks[t].getKind() == TokenKind::String; ++t)
            braces = braces || spelling(t).find_first_of("{}") != std::string_view::npos;
          if (literal < end && toks[literal].getKind() == TokenKind::String && braces)
            fmtBreakFormat(k + 1, first, end);
        }
      }
    }
    // {fmt}'s formatter of a program's types (OpenTTD's core/format.hpp) is their text in kpp, an appendTo (design.md 14),
    // which convertToKpp's pass writes after the member function the formatter's value is: a definition of a specialization
    // of fmt::formatter whose members are aliases, a parse that is its base formatter's (`return parent::parse(ctx);`)
    // and a format that writes one value through its base formatter (`return parent::format(t.base(), ctx);`, parent an
    // alias of the base or the base named), which writes it as kpp's text of that value does: a number's digits, a text.
    // subject: its first argument; conceptName: the concept its parameter subject is constrained by (`template
    // <ConvertibleThroughBase T, typename Char>`, `requires ConvertibleThroughBase<T>`), UINT32_MAX for a class's own
    // specialization (`fmt::formatter<Label>`); member: the member function of the formatted object the value is (`base`).
    // enumerations: the formatter of every enumeration (`requires std::is_enum_v<E>`), whose value is a conversion of the
    // enumeration, the number the fmt rewrite writes an enumeration's field as (fmtKindOf); member is empty.
    struct FmtFormatter
    {
      const ClassDecl* specialization = nullptr;
      const Type* subject = nullptr;
      uint32_t conceptName = UINT32_MAX;
      std::string member;
      bool enumerations = false;
    };
    static bool fmtFormatterShape(const ClassDecl* c, const SymbolTable& symbols, FmtFormatter& out)
    {
      auto spelled = [&](const NamePart& part, std::string_view s) { return part.symbol != UINT32_MAX && symbols.name(part.symbol) == s; };
      const QualifiedName& n = c->name;
      if (!c->isDefinition || n.empty() || !n.last().hasTemplateArgs || n.last().templateArgs.empty() || n.global)
        return false;
      auto* space = c->parent && c->parent->kind == NodeKind::NamespaceDecl ? static_cast<const NamespaceDecl*>(c->parent) : nullptr;
      bool inFmt = n.parts.size() == 1 && space && space->name != UINT32_MAX && symbols.name(space->name) == "fmt";
      if (!spelled(n.last(), "formatter") || !(inFmt || (n.parts.size() == 2 && spelled(n.parts[0], "fmt") && !n.parts[0].hasTemplateArgs)))
        return false;
      const Node* first = n.last().templateArgs[0];
      if (!first || first->kind != NodeKind::NamedType)
        return false;
      out = FmtFormatter{};
      out.specialization = c;
      out.subject = static_cast<const Type*>(first);
      // the parameter the subject is, and what constrains it (a parameter no concept constrains is every type, which no
      // class's appendTo is)
      const QualifiedName& sn = static_cast<const NamedType*>(first)->name;
      const TemplateParamDecl* param = nullptr;
      for (Decl* tp : c->templateParams)
        if (tp->kind == NodeKind::TemplateParamDecl && sn.parts.size() == 1 && !sn.parts[0].hasTemplateArgs &&
            static_cast<TemplateParamDecl*>(tp)->name == sn.parts[0].symbol)
          param = static_cast<const TemplateParamDecl*>(tp);
      if (param)
      {
        const QualifiedName* constraint = nullptr;
        if (param->valueType && param->valueType->kind == NodeKind::NamedType && param->isType)
          constraint = &static_cast<const NamedType*>(param->valueType)->name;
        else if (c->requiresClause && c->requiresClause->kind == NodeKind::NameExpr)
          constraint = &static_cast<const NameExpr*>(c->requiresClause)->name;
        if (!constraint || constraint->empty())
          return false;
        // (`requires C<T>`: C's argument is the parameter)
        if (constraint->last().hasTemplateArgs)
        {
          const Span<Node*>& args = constraint->last().templateArgs;
          if (args.size() != 1 || !args[0] || args[0]->kind != NodeKind::NamedType)
            return false;
          const QualifiedName& argument = static_cast<const NamedType*>(args[0])->name;
          if (argument.parts.size() != 1 || argument.parts[0].symbol != param->name)
            return false;
        }
        else if (!param->valueType)
          return false;
        out.enumerations = constraint->parts.size() == 2 && spelled(constraint->parts[0], "std") && spelled(constraint->parts[1], "is_enum_v");
        if (!out.enumerations)
        {
          if (constraint->parts.size() != 1 || constraint->last().symbol == UINT32_MAX)
            return false;
          out.conceptName = constraint->last().symbol;
        }
      }
      // its members: aliases, format and parse
      const FunctionDecl* format = nullptr;
      const FunctionDecl* parse = nullptr;
      for (Decl* m : c->members)
      {
        if (m->kind == NodeKind::UsingAliasDecl || (m->kind == NodeKind::VariableDecl && (m->flags & DF_Typedef)))
          continue;
        if (m->kind != NodeKind::FunctionDecl)
          return false;
        auto* f = static_cast<const FunctionDecl*>(m);
        if (f->name.parts.size() != 1 || f->name.last().special != 0)
          return false;
        if (spelled(f->name.last(), "format") && !format)
          format = f;
        else if (spelled(f->name.last(), "parse") && !parse)
          parse = f;
        else
          return false;
      }
      // `return X::name(..., ctx);`, ctx the function's last parameter: its call's arguments
      auto baseCall = [&](const FunctionDecl* f, std::string_view name, size_t arguments) -> const CallExpr*
      {
        if (!f->body || f->body->kind != NodeKind::BlockStmt || f->params.size() != arguments)
          return nullptr;
        auto* block = static_cast<const BlockStmt*>(f->body);
        if (block->stmts.size() != 1 || block->stmts[0]->kind != NodeKind::ReturnStmt)
          return nullptr;
        const Expr* value = static_cast<const ReturnStmt*>(block->stmts[0])->value;
        if (!value || value->kind != NodeKind::CallExpr)
          return nullptr;
        auto* call = static_cast<const CallExpr*>(value);
        if (!call->callee || call->callee->kind != NodeKind::NameExpr || call->args.size() != arguments)
          return nullptr;
        const QualifiedName& callee = static_cast<const NameExpr*>(call->callee)->name;
        if (callee.parts.size() < 2 || !spelled(callee.last(), name) || callee.last().hasTemplateArgs)
          return nullptr;
        const Expr* context = call->args[arguments - 1];
        if (f->params[arguments - 1]->kind != NodeKind::ParamDecl || !context || context->kind != NodeKind::NameExpr ||
            static_cast<const NameExpr*>(context)->name.parts.size() != 1 ||
            static_cast<const NameExpr*>(context)->name.parts[0].symbol != static_cast<const ParamDecl*>(f->params[arguments - 1])->name)
          return nullptr;
        return call;
      };
      if (!format || (parse && !baseCall(parse, "parse", 1)))
        return false;
      const CallExpr* written = baseCall(format, "format", 2);
      if (!written || format->params[0]->kind != NodeKind::ParamDecl)
        return false;
      uint32_t object = static_cast<const ParamDecl*>(format->params[0])->name;
      auto isObject = [&](const Expr* e)
      {
        return e && e->kind == NodeKind::NameExpr && static_cast<const NameExpr*>(e)->name.parts.size() == 1 &&
               static_cast<const NameExpr*>(e)->name.parts[0].symbol == object;
      };
      const Expr* value = written->args[0];
      if (out.enumerations)
      {
        // (a conversion of the enumeration: `underlying_type(e)`, `std::to_underlying(e)`, `static_cast<U>(e)`)
        bool converted = (value->kind == NodeKind::CallExpr && static_cast<const CallExpr*>(value)->args.size() == 1 &&
                          isObject(static_cast<const CallExpr*>(value)->args[0])) ||
                         (value->kind == NodeKind::FunctionalCastExpr && static_cast<const FunctionalCastExpr*>(value)->args.size() == 1 &&
                          isObject(static_cast<const FunctionalCastExpr*>(value)->args[0])) ||
                         (value->kind == NodeKind::NamedCastExpr && isObject(static_cast<const NamedCastExpr*>(value)->operand));
        return converted;
      }
      if (value->kind != NodeKind::CallExpr || !static_cast<const CallExpr*>(value)->args.empty())
        return false;
      const Expr* callee = static_cast<const CallExpr*>(value)->callee;
      if (!callee || callee->kind != NodeKind::MemberExpr || static_cast<const MemberExpr*>(callee)->op != P::Dot ||
          !isObject(static_cast<const MemberExpr*>(callee)->base))
        return false;
      const QualifiedName& member = static_cast<const MemberExpr*>(callee)->member;
      if (member.parts.size() != 1 || member.parts[0].hasTemplateArgs || member.parts[0].special != 0 || member.parts[0].symbol == UINT32_MAX)
        return false;
      out.member = std::string(symbols.name(member.parts[0].symbol));
      return true;
    }
    // Whether type is a number: an arithmetic type, by its keywords or the standard names of an exact integer type.
    static bool fmtNumberType(const Type* t, const SymbolTable& symbols)
    {
      while (t && t->kind == NodeKind::ConstType)
        t = static_cast<const ConstType*>(t)->inner;
      if (!t)
        return false;
      if (t->kind == NodeKind::BuiltinType)
        switch (static_cast<const BuiltinType*>(t)->keyword)
        {
          case Kw::bool_:
          case Kw::char_:
          case Kw::short_:
          case Kw::int_:
          case Kw::long_:
          case Kw::unsigned_:
          case Kw::signed_:
          case Kw::float_:
          case Kw::double_: return true;
          default: return false;
        }
      if (t->kind != NodeKind::NamedType)
        return false;
      const QualifiedName& n = static_cast<const NamedType*>(t)->name;
      if (n.parts.empty() || n.last().hasTemplateArgs || n.last().symbol == UINT32_MAX || n.parts.size() > 2 ||
          (n.parts.size() == 2 && (n.parts[0].symbol == UINT32_MAX || symbols.name(n.parts[0].symbol) != "std")))
        return false;
      static const std::set<std::string_view> exact = {"int8_t",  "uint8_t",  "int16_t", "uint16_t",  "int32_t",  "uint32_t",
                                                       "int64_t", "uint64_t", "size_t",  "ptrdiff_t", "intptr_t", "uintptr_t",
                                                       "intmax_t", "uintmax_t"};
      if (exact.count(symbols.name(n.last().symbol)))
        return true;
      // (glibc's sys/types.h names, which OpenTTD's code uses on Unix and the conversion does not read: fmtKindOfType's)
      std::string_view name = symbols.name(n.last().symbol);
      return n.parts.size() == 1 && !static_cast<const NamedType*>(t)->resolved && (name == "uint" || name == "ushort" || name == "ulong");
    }
    // Whether type, in class c, is a number or a type of c's template parameters (which its instances give: parameter, where
    // given, is that one's index, -1 for a number), also through c's aliases (`using BaseType = TBaseType;`) and a
    // reference.
    static bool fmtNumberOrParameter(const Type* t, const ClassDecl* c, const SymbolTable& symbols, int* parameter = nullptr, int depth = 0)
    {
      while (t && (t->kind == NodeKind::ConstType || t->kind == NodeKind::LRefType))
        t = t->kind == NodeKind::ConstType ? static_cast<const ConstType*>(t)->inner : static_cast<const LRefType*>(t)->referenced;
      if (!t || depth > 8)
        return false;
      if (parameter)
        *parameter = -1;
      if (fmtNumberType(t, symbols))
        return true;
      if (t->kind != NodeKind::NamedType)
        return false;
      const QualifiedName& n = static_cast<const NamedType*>(t)->name;
      if (n.parts.size() != 1 || n.global || n.parts[0].hasTemplateArgs || n.parts[0].symbol == UINT32_MAX)
        return false;
      uint32_t name = n.parts[0].symbol;
      for (uint32_t k = 0; k < c->templateParams.size(); ++k)
        if (auto* tp = static_cast<TemplateParamDecl*>(c->templateParams[k]);
            tp->kind == NodeKind::TemplateParamDecl && tp->isType && tp->name == name)
        {
          if (parameter)
            *parameter = int(k);
          return true;
        }
      for (Decl* m : c->members)
        if (m->kind == NodeKind::UsingAliasDecl && static_cast<UsingAliasDecl*>(m)->name == name)
          return fmtNumberOrParameter(static_cast<UsingAliasDecl*>(m)->type, c, symbols, parameter, depth + 1);
        else if (m->kind == NodeKind::VariableDecl && (m->flags & DF_Typedef) && static_cast<VariableDecl*>(m)->name.parts.size() == 1 &&
                 static_cast<VariableDecl*>(m)->name.parts[0].symbol == name)
          return fmtNumberOrParameter(static_cast<VariableDecl*>(m)->type, c, symbols, parameter, depth + 1);
      // (an alias the program declares elsewhere: `typedef uint32_t TileIndexBase;`)
      const Decl* d = static_cast<const NamedType*>(t)->resolved;
      if (d && d->kind == NodeKind::UsingAliasDecl && d->templateParams.empty())
        return fmtNumberOrParameter(static_cast<const UsingAliasDecl*>(d)->type, c, symbols, parameter, depth + 1);
      if (d && d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef))
        return fmtNumberOrParameter(static_cast<const VariableDecl*>(d)->type, c, symbols, parameter, depth + 1);
      return false;
    }
    // Whether type is a text, as kpp's text and {fmt} write it alike: std::string, std::string_view, a pointer to char.
    static bool fmtTextType(const Type* t, const SymbolTable& symbols)
    {
      while (t && (t->kind == NodeKind::ConstType || t->kind == NodeKind::LRefType))
        t = t->kind == NodeKind::ConstType ? static_cast<const ConstType*>(t)->inner : static_cast<const LRefType*>(t)->referenced;
      if (t && t->kind == NodeKind::PointerType)
      {
        const Type* pointee = static_cast<const PointerType*>(t)->pointee;
        while (pointee && pointee->kind == NodeKind::ConstType)
          pointee = static_cast<const ConstType*>(pointee)->inner;
        return pointee && pointee->kind == NodeKind::BuiltinType && static_cast<const BuiltinType*>(pointee)->keyword == Kw::char_ &&
               !static_cast<const BuiltinType*>(pointee)->isUnsigned && !static_cast<const BuiltinType*>(pointee)->isSigned;
      }
      if (!t || t->kind != NodeKind::NamedType)
        return false;
      const QualifiedName& n = static_cast<const NamedType*>(t)->name;
      return n.parts.size() == 2 && !n.global && !n.parts[0].hasTemplateArgs && !n.parts[1].hasTemplateArgs && n.parts[0].symbol != UINT32_MAX &&
             n.parts[1].symbol != UINT32_MAX && symbols.name(n.parts[0].symbol) == "std" &&
             (symbols.name(n.parts[1].symbol) == "string" || symbols.name(n.parts[1].symbol) == "string_view");
    }
    // Whether class c's own members meet a concept (fmtFormatterShape's), as far as the converter reads one: its
    // definition a requires-expression of one parameter of its type parameter (`requires(T const a)`), whose type
    // requirements name a member type (`typename T::BaseType`: c declares a type of that name) and whose other
    // requirements call a member function on the parameter (`{ a.base() } noexcept -> std::convertible_to<int64_t>`: c
    // declares a function of that name taking that many arguments, const where the parameter is, noexcept where the
    // requirement asks, its result a number, or a type c's template parameters give, where it is to convert to a number).
    // A requirement of any other form is none the converter decides: false, and c gets no appendTo by it.
    static bool fmtMeetsConcept(const ClassDecl* c, const VariableDecl* conceptDecl, const SymbolTable& symbols)
    {
      if (!conceptDecl->init || conceptDecl->init->kind != NodeKind::RequiresExpr || conceptDecl->templateParams.size() != 1 ||
          conceptDecl->templateParams[0]->kind != NodeKind::TemplateParamDecl)
        return false;
      uint32_t typeParam = static_cast<TemplateParamDecl*>(conceptDecl->templateParams[0])->name;
      auto* r = static_cast<const RequiresExpr*>(conceptDecl->init);
      if (r->params.size() != 1 || r->params[0]->kind != NodeKind::ParamDecl || !r->nested.empty() ||
          r->resultConstraints.size() != r->requirements.size() || r->noexceptRequired.size() != r->requirements.size())
        return false;
      auto* param = static_cast<const ParamDecl*>(r->params[0]);
      bool constParam = false;
      const Type* t = param->type;
      while (t && (t->kind == NodeKind::ConstType || t->kind == NodeKind::LRefType))
      {
        constParam = constParam || t->kind == NodeKind::ConstType;
        t = t->kind == NodeKind::ConstType ? static_cast<const ConstType*>(t)->inner : static_cast<const LRefType*>(t)->referenced;
      }
      if (!t || t->kind != NodeKind::NamedType || param->name == UINT32_MAX || static_cast<const NamedType*>(t)->name.parts.size() != 1 ||
          static_cast<const NamedType*>(t)->name.parts[0].symbol != typeParam)
        return false;
      for (const Type* required : r->typeRequirements)
      {
        if (!required || required->kind != NodeKind::NamedType)
          return false;
        const QualifiedName& n = static_cast<const NamedType*>(required)->name;
        if (n.parts.size() != 2 || n.parts[0].symbol != typeParam || n.parts[0].hasTemplateArgs || n.parts[1].hasTemplateArgs ||
            n.parts[1].symbol == UINT32_MAX)
          return false;
        bool declared = false;
        for (Decl* m : c->members)
          declared = declared || (m->kind == NodeKind::UsingAliasDecl && static_cast<UsingAliasDecl*>(m)->name == n.parts[1].symbol) ||
                     (m->kind == NodeKind::VariableDecl && (m->flags & DF_Typedef) && static_cast<VariableDecl*>(m)->name.parts.size() == 1 &&
                      static_cast<VariableDecl*>(m)->name.parts[0].symbol == n.parts[1].symbol) ||
                     (m->kind == NodeKind::ClassDecl && !static_cast<ClassDecl*>(m)->name.empty() &&
                      static_cast<ClassDecl*>(m)->name.parts.size() == 1 && static_cast<ClassDecl*>(m)->name.last().symbol == n.parts[1].symbol);
        if (!declared)
          return false;
      }
      for (size_t i = 0; i < r->requirements.size(); ++i)
      {
        const Expr* e = r->requirements[i];
        if (!e || e->kind != NodeKind::CallExpr)
          return false;
        auto* call = static_cast<const CallExpr*>(e);
        if (!call->callee || call->callee->kind != NodeKind::MemberExpr)
          return false;
        auto* m = static_cast<const MemberExpr*>(call->callee);
        if (m->op != P::Dot || !m->base || m->base->kind != NodeKind::NameExpr || static_cast<const NameExpr*>(m->base)->name.parts.size() != 1 ||
            static_cast<const NameExpr*>(m->base)->name.parts[0].symbol != param->name || m->member.parts.size() != 1 ||
            m->member.parts[0].hasTemplateArgs || m->member.parts[0].special != 0)
          return false;
        uint32_t name = m->member.parts[0].symbol;
        // the result's constraint: `std::convertible_to<X>`, X a number
        const Type* constraint = r->resultConstraints[i];
        if (constraint)
        {
          if (constraint->kind != NodeKind::NamedType)
            return false;
          const QualifiedName& cn = static_cast<const NamedType*>(constraint)->name;
          if (cn.parts.size() != 2 || cn.parts[0].symbol == UINT32_MAX || symbols.name(cn.parts[0].symbol) != "std" ||
              cn.parts[1].symbol == UINT32_MAX || symbols.name(cn.parts[1].symbol) != "convertible_to" || cn.parts[1].templateArgs.size() != 1 ||
              !cn.parts[1].templateArgs[0] || !fmtNumberType(static_cast<const Type*>(cn.parts[1].templateArgs[0]), symbols))
            return false;
        }
        bool met = false;
        for (Decl* d : c->members)
        {
          if (d->kind != NodeKind::FunctionDecl || (d->flags & DF_Static))
            continue;
          auto* f = static_cast<const FunctionDecl*>(d);
          if (f->name.parts.size() != 1 || f->name.last().symbol != name || f->name.last().special != 0)
            continue;
          size_t required = 0;
          for (Decl* p : f->params)
            required += p->kind == NodeKind::ParamDecl && !static_cast<ParamDecl*>(p)->defaultValue;
          met = met || (f->params.size() >= call->args.size() && required <= call->args.size() && (!constParam || (f->flags & DF_Const)) &&
                        (!r->noexceptRequired[i] || (f->flags & DF_Noexcept)) &&
                        (!constraint || fmtNumberOrParameter(f->returnType, c, symbols)));
        }
        if (!met)
          return false;
      }
      return true;
    }
    // The member functions after which convertToKpp's pass writes an appendTo (fmtFormatterShape), with its line, and the
    // formatters it writes so, which go.
    const std::map<const Decl*, std::string>* fmtTextMembers = nullptr;
    const std::set<const Decl*>* fmtFormatters = nullptr;
    // The members after which that pass writes the appendTo of a class the program's format_as gives a text, with its line
    // (`out << format_as(*this)`): only where to write it, where fmtTextMembers' functions are a formatter's value too.
    const std::map<const Decl*, std::string>* fmtFormatAsMembers = nullptr;
    // The program's formatter of every enumeration (`requires std::is_enum_v<E>`, OpenTTD's core/format.hpp), which
    // becomes fmtText (FileConverterDeclarations), or null.
    const Decl* fmtEnumerationsFormatter = nullptr;
    // The concepts of the formatters that go, each with the member function whose value it writes (convertToKpp's
    // fmtTextConcepts): fmtText has an overload for the values each takes.
    const std::vector<std::pair<std::string, std::string>>* fmtTextConcepts = nullptr;
