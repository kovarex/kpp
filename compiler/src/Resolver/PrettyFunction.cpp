// GlobalScope::Impl::Walker::prettyFunctionText (its declaration in Walker.hpp): GCC's and clang's `__PRETTY_FUNCTION__`, the
// function's signature as clang 19 writes it, for the instance a walk types. Its parts as clang prints them:
// - `static ` before a static member function and `virtual ` before a virtual one (an override, a virtual destructor too);
// - the return type and the parameters' types as the declaration writes them (a typedef's or a template parameter's name stays,
//   `T *tp(const T &, T *)`), each in clang's spelling: a space before `*` and `&`, qualifiers after a pointer's `*`
//   (`const char *const`), C's types by their own names (`unsigned` is `unsigned int`), an array or a function parameter as the
//   pointer it is; no return type for a constructor or a destructor, a conversion function's its type
//   (`int S::operator int() const`), a trailing return type in front, `auto` for a lambda's;
// - the name with the namespaces and classes it is declared in, a class template's instance with its arguments
//   (`Box<int, 3>::put`), an unnamed namespace as `(anonymous namespace)`; a lambda's call operator after its function's name and
//   parameters (`auto f(int)::(anonymous class)::operator()(int) const`);
// - the member's `const`, `volatile`, `&` and `&&` (never `noexcept`);
// - the arguments of the templates it is in, outermost first, by the names their declarations give the parameters (`[T = int,
//   N = 3]`; a pack's `Ts = <int, char>`), as clang prints types and values (`std::basic_string<char>`, `5ULL`, `'c'`).
// What kpp does not write clang's text for (a local class's member, a lambda in a template's code or in another lambda, a
// partial specialisation's member, `auto` and decltype parameters, an enumerator as an argument, ...) is an error, never a
// text of kpp's own.
#include "GlobalScopeImpl.hpp"

namespace
{
// clang's spelling of the types a declaration writes (its syntax) and of the types and values a template's instance is made of.
struct ClangText
{
  const SymbolTable& symbols;
  const ParsedFile* file;
  std::string why; // the first thing the text could not be written for

  bool fail(const std::string& what)
  {
    if (this->why.empty())
      this->why = what;
    return false;
  }

  static std::string joined(const std::string& base, const std::string& inner)
  {
    if (inner.empty())
      return base;
    return base + (inner[0] == '[' ? "" : " ") + inner;
  }

  static std::string qualifiers(bool isConst, bool isVolatile)
  {
    return std::string(isConst ? "const" : "") + (isConst && isVolatile ? " " : "") + (isVolatile ? "volatile" : "");
  }

  // A pointer's, reference's or member pointer's mark (`*`, `&`, `&&`) with the pointer's own qualifiers (`*const`), before what
  // the declarator has after it (another level, a parenthesised one when the type pointed to is an array or a function).
  static std::string marked(const std::string& mark, const std::string& cv, const std::string& inner, bool parenthesise)
  {
    std::string out = mark + cv + (inner.empty() || cv.empty() ? "" : " ") + inner;
    return parenthesise ? "(" + out + ")" : out;
  }

  // An expression a declaration writes as a template argument or an array's bound: a literal or a name.
  bool expression(const Expr* e, std::string& out)
  {
    while (e && e->kind == NodeKind::ParenExpr)
      e = static_cast<const ParenExpr*>(e)->inner;
    if (!e)
      return fail("an expression it does not know");
    if (e->kind == NodeKind::LiteralExpr && this->file && this->file->tokens && e->token < this->file->tokens->size())
    {
      const Token& t = (*this->file->tokens)[e->token];
      out = std::string(this->file->text.substr(t.offset, t.length));
      return true;
    }
    if (e->kind == NodeKind::NameExpr)
      return name(static_cast<const NameExpr*>(e)->name, out);
    return fail("a template argument or an array bound that is not a literal or a name");
  }

  bool name(const QualifiedName& n, std::string& out)
  {
    out = n.global ? "::" : "";
    for (size_t i = 0; i < n.parts.size(); ++i)
    {
      const NamePart& part = n.parts[i];
      if (part.special != 0 || part.symbol == UINT32_MAX)
        return fail("a type named by an operator or a destructor");
      out += (i ? "::" : "") + std::string(this->symbols.name(part.symbol));
      if (!part.hasTemplateArgs)
        continue;
      std::string args;
      for (size_t a = 0; a < part.templateArgs.size(); ++a)
      {
        const Node* arg = part.templateArgs[a];
        std::string one;
        bool isType = arg && arg->kind >= NodeKind::NamedType && arg->kind <= NodeKind::PackType;
        if (!(isType ? written(static_cast<const Type*>(arg), "", "", one) : expression(static_cast<const Expr*>(arg), one)))
          return false;
        args += (a ? ", " : "") + one;
      }
      out += "<" + args + ">";
    }
    return true;
  }

  // A builtin type's name as clang prints it: `unsigned int` for `unsigned`, `long` for `long int`, `int` for `signed`.
  static std::string builtin(const BuiltinType* b)
  {
    std::string word(keywordSpelling(b->keyword));
    if (b->keyword == Kw::int_ || b->keyword == Kw::short_)
    {
      std::string size = b->keyword == Kw::short_ ? "short" : b->longCount == 2 ? "long long" : b->longCount == 1 ? "long" : "int";
      return b->isUnsigned ? "unsigned " + size : size;
    }
    if (b->keyword == Kw::char_)
      return b->isUnsigned ? "unsigned char" : b->isSigned ? "signed char" : "char";
    if (b->keyword == Kw::double_ && b->longCount)
      return "long double";
    return word;
  }

  // Type t as a declaration writes it, around inner (what the declarator has inside: `*`, `(&)[3]`); cv: the qualifiers of
  // the type that t names (a ConstType's above it), which go before a named type's name and after a pointer's `*`.
  bool written(const Type* t, const std::string& inner, const std::string& cv, std::string& out)
  {
    if (!t)
      return fail("a type it does not know");
    auto withCv = [&](const std::string& base) { return joined(cv.empty() ? base : cv + " " + base, inner); };
    switch (t->kind)
    {
      case NodeKind::NamedType:
      {
        auto* n = static_cast<const NamedType*>(t);
        if (n->elaborated)
          return fail("a type written with `struct`, `class` or `union`");
        if (this->file && this->file->tokens && t->token < this->file->tokens->size() && (*this->file->tokens)[t->token].is(P::Caret) &&
            n->name.parts.size() && n->name.last().templateArgs.size() == 1)
        {
          // `Item^`, kpp's owner (design.md "T^"), which C++ has no spelling of: as kpp writes and prints it
          std::string owned;
          if (!written(static_cast<const Type*>(n->name.last().templateArgs[0]), "", "", owned))
            return false;
          out = withCv(owned + "^");
          return true;
        }
        std::string spelled;
        if (!name(n->name, spelled))
          return false;
        out = withCv((n->typename_ ? "typename " : "") + spelled);
        return true;
      }
      case NodeKind::BuiltinType:
        out = withCv(builtin(static_cast<const BuiltinType*>(t)));
        return true;
      case NodeKind::ConstType:
      {
        auto* c = static_cast<const ConstType*>(t);
        bool isConst = c->isConst || cv.find("const") != std::string::npos;
        bool isVolatile = c->isVolatile || cv.find("volatile") != std::string::npos;
        return written(c->inner, inner, qualifiers(isConst, isVolatile), out);
      }
      case NodeKind::PointerType:
      case NodeKind::LRefType:
      case NodeKind::RRefType:
      {
        const Type* to = t->kind == NodeKind::PointerType ? static_cast<const PointerType*>(t)->pointee
                       : t->kind == NodeKind::LRefType    ? static_cast<const LRefType*>(t)->referenced
                                                          : static_cast<const RRefType*>(t)->referenced;
        const Type* bare = to;
        while (bare && bare->kind == NodeKind::ConstType)
          bare = static_cast<const ConstType*>(bare)->inner;
        bool parenthesise = bare && (bare->kind == NodeKind::ArrayType || bare->kind == NodeKind::FunctionType);
        std::string mark = t->kind == NodeKind::PointerType ? "*" : t->kind == NodeKind::LRefType ? "&" : "&&";
        // (a reference's own qualifiers are none: `int& const` is `int&`)
        return written(to, marked(mark, t->kind == NodeKind::PointerType ? cv : "", inner, parenthesise), "", out);
      }
      case NodeKind::ArrayType:
      {
        auto* a = static_cast<const ArrayType*>(t);
        std::string bound;
        if (a->size && !expression(a->size, bound))
          return false;
        return written(a->element, inner + "[" + bound + "]", cv, out);
      }
      case NodeKind::FunctionType:
      {
        auto* f = static_cast<const FunctionType*>(t);
        std::string params;
        if (!parameterList(f->params, f->isVariadic, params))
          return false;
        std::string after = inner + "(" + params + ")";
        if (f->isConst || f->isVolatile)
          after += " " + qualifiers(f->isConst, f->isVolatile);
        if (f->refQualifier)
          after += f->refQualifier == uint8_t(FunctionDecl::RefQualifier::LValue) ? " &" : " &&";
        return written(f->result, after, "", out);
      }
      case NodeKind::PackType:
      {
        // `Ts...`, `const Ts &...`: the pattern, then the ellipsis
        if (!written(static_cast<const PackType*>(t)->pattern, inner, cv, out))
          return false;
        out += "...";
        return true;
      }
      case NodeKind::AutoType:
        if (static_cast<const AutoType*>(t)->constraint)
          return fail("a constrained `auto`");
        out = withCv(static_cast<const AutoType*>(t)->isDecltypeAuto ? "decltype(auto)" : "auto");
        return true;
      default:
        return fail("a decltype, member pointer or other type of its declaration");
    }
  }

  // A parameter's type as clang writes it in the signature: an array or a function as the pointer it is (`int a[]` is
  // `int *`), top-level qualifiers kept (`const int`, `int *const`).
  bool parameter(const ParamDecl* p, std::string& out)
  {
    const Type* t = p->type;
    if (t && t->kind == NodeKind::ArrayType)
    {
      const Type* element = static_cast<const ArrayType*>(t)->element;
      const Type* bare = element;
      while (bare && bare->kind == NodeKind::ConstType)
        bare = static_cast<const ConstType*>(bare)->inner;
      return written(element, bare && bare->kind == NodeKind::ArrayType ? "(*)" : "*", "", out);
    }
    if (t && t->kind == NodeKind::FunctionType)
      return written(t, "(*)", "", out);
    if (t && t->kind == NodeKind::AutoType)
      return fail("an `auto` parameter");
    return written(t, "", "", out);
  }

  bool parameterList(Span<Decl*> params, bool variadic, std::string& out)
  {
    out.clear();
    for (size_t i = 0; i < params.size(); ++i)
    {
      if (!params[i] || params[i]->kind != NodeKind::ParamDecl)
        return fail("a parameter it does not know");
      std::string one;
      auto* p = static_cast<const ParamDecl*>(params[i]);
      if (!parameter(p, one))
        return false;
      if (p->isPack && (!p->type || p->type->kind != NodeKind::PackType))
        one += "..."; // (`Ts... ts`: the parameter is the pack)
      out += (i ? ", " : "") + one;
    }
    if (variadic)
      out += params.empty() ? "..." : ", ...";
    return true;
  }

  // The namespaces and classes around d, each followed by `::`, as clang names them; classes is what writes a class (a class
  // template's instance with its arguments). Fails at a function (a local class) or a lambda's closure.
  template<typename Class>
  bool path(const Decl* d, Class&& classes, std::string& out)
  {
    std::vector<const Decl*> chain;
    for (const Decl* p = d; p; p = p->parent)
      chain.push_back(p);
    out.clear();
    for (size_t i = chain.size(); i-- > 0;)
    {
      const Decl* p = chain[i];
      if (p->kind == NodeKind::NamespaceDecl)
      {
        auto* ns = static_cast<const NamespaceDecl*>(p);
        if (ns->isInline)
          continue; // (clang leaves an inline namespace out: `std::basic_string`)
        out += ns->name == UINT32_MAX ? std::string("(anonymous namespace)") : TypeTable::namespaceName(ns, this->symbols);
        out += "::";
      }
      else if (p->kind == NodeKind::ClassDecl || p->kind == NodeKind::EnumDecl)
      {
        std::string one;
        if (!classes(p, one))
          return false;
        out += one + "::";
      }
      else if (p->kind == NodeKind::FunctionDecl)
        return fail("a member of a class declared in a function");
      else
        return fail("a function declared where it has no name clang gives");
    }
    return true;
  }

  // A class's or an enumeration's own name, empty when it has none.
  std::string ownName(const Decl* d) const
  {
    const QualifiedName& n = d->kind == NodeKind::ClassDecl ? static_cast<const ClassDecl*>(d)->name : static_cast<const EnumDecl*>(d)->name;
    if (n.empty() || n.last().symbol == UINT32_MAX)
      return std::string();
    return std::string(this->symbols.name(n.last().symbol));
  }

  // A class type or an enumeration as clang prints it, with its namespaces and classes (`std::basic_string<char>`; here
  // kpp's own classes, `std::String`).
  bool typeName(const Ty* t, std::string& out)
  {
    const Decl* d = t->decl;
    if (!d || (d->kind != NodeKind::ClassDecl && d->kind != NodeKind::EnumDecl))
      return fail("a type it does not know");
    if (d->kind == NodeKind::ClassDecl && (static_cast<const ClassDecl*>(d)->isClosure || static_cast<const ClassDecl*>(d)->lambda))
      return fail("a lambda's type as a template argument");
    std::string own = ownName(d);
    if (own.empty())
      return fail("an unnamed class as a template argument");
    std::string around;
    auto outer = [&](const Decl* c, std::string& one)
    {
      if (!c->templateParams.empty() || (c->flags & DF_Specialization))
        return fail("a class nested in a class template as a template argument");
      one = ownName(c);
      return !one.empty() || fail("an unnamed class");
    };
    if (!path(d->parent, outer, around))
      return false;
    if (d->kind == NodeKind::ClassDecl && (d->flags & DF_Specialization) && t->args.empty())
      return fail("a specialisation as a template argument");
    out = around + own;
    if (t->args.empty())
      return true;
    std::string args;
    for (size_t i = 0; i < t->args.size(); ++i)
    {
      std::string one;
      if (!argument(t->args[i], one, true))
        return false;
      if (!one.empty())
        args += (args.empty() ? "" : ", ") + one;
    }
    out += "<" + args + ">";
    return true;
  }

  // A value as clang prints a template's argument: `3`, `3U`, `-1L`, `5ULL`, `true`, `'c'`, `'\n'`, `'\x05'`.
  bool value(const Ty* t, std::string& out)
  {
    const Ty* of = t->inner;
    if (!of || t->decl || t->isObjectValue() || !t->args.empty())
      return fail("an argument that is a function, a member or an object");
    switch (of->kind)
    {
      case TyKind::Bool:
        out = t->value ? "true" : "false";
        return true;
      case TyKind::Int:
      {
        if (of->bits < 32)
          return fail("an argument of a type narrower than int");
        std::string suffix = std::string(of->isUnsigned ? "U" : "") + (of->isLong() ? "L" : of->bits == 64 ? "LL" : "");
        out = (of->isUnsigned ? std::to_string(uint64_t(t->value)) : std::to_string(t->value)) + suffix;
        return true;
      }
      case TyKind::Char:
      {
        if (of->bits != 8 || of->isUnsigned || of->isWchar())
          return fail("an argument of a character type but char");
        auto c = (unsigned char)t->value;
        static const char* const named[] = {"\\a", "\\b", "\\t", "\\n", "\\v", "\\f", "\\r"};
        if (c >= 7 && c <= 13)
          out = std::string("'") + named[c - 7] + "'";
        else if (c == '\'' || c == '\\')
          out = std::string("'\\") + char(c) + "'";
        else if (c >= 32 && c < 127)
          out = std::string("'") + char(c) + "'";
        else
        {
          char buf[8];
          snprintf(buf, sizeof buf, "'\\x%02x'", c);
          out = buf;
        }
        return true;
      }
      default:
        return fail("an argument that is an enumerator, a pointer or a floating point value");
    }
  }

  // A template's argument as clang prints it: a type, a value, a pack's elements (spliced: inside angle brackets of a class's,
  // `<int, char>` alone in the template list).
  bool argument(const Ty* t, std::string& out, bool spliced)
  {
    if (!t)
      return fail("an argument the walk does not know");
    if (t->kind == TyKind::Value)
      return value(t, out);
    if (t->kind == TyKind::Pack)
    {
      std::string elements;
      for (size_t i = 0; i < t->args.size(); ++i)
      {
        std::string one;
        if (!argument(t->args[i], one, true))
          return false;
        elements += (i ? ", " : "") + one;
      }
      out = spliced ? elements : "<" + elements + ">";
      return true;
    }
    return type(t, "", out);
  }

  // A type as clang prints a template's argument (its canonical type: C's names, classes with their namespaces).
  bool type(const Ty* t, const std::string& inner, std::string& out)
  {
    if (!t)
      return fail("a type the walk does not know");
    bool qualifiersAfter = t->kind == TyKind::Pointer;
    std::string cv = qualifiers(t->isConst, t->isVolatile);
    auto base = [&](const std::string& name) { return joined(cv.empty() ? name : cv + " " + name, inner); };
    switch (t->kind)
    {
      case TyKind::Void: out = base("void"); return true;
      case TyKind::Bool: out = base("bool"); return true;
      case TyKind::Nullptr: out = base("std::nullptr_t"); return true;
      case TyKind::Char:
        out = base(t->isWchar() ? "wchar_t" : t->bits == 8 ? (t->isUnsigned ? "char8_t" : "char") : t->bits == 16 ? "char16_t" : "char32_t");
        return true;
      case TyKind::Int:
      {
        std::string size = t->isLong() ? "long" : t->bits == 8 ? "char" : t->bits == 16 ? "short" : t->bits == 32 ? "int"
                         : t->bits == 64 ? "long long" : "__int128";
        out = base(t->isUnsigned ? "unsigned " + size : t->bits == 8 ? "signed char" : size);
        return true;
      }
      case TyKind::Float:
        if (t->bits != 32 && t->bits != 64)
          return fail("a floating point type but float and double");
        out = base(t->bits == 32 ? "float" : "double");
        return true;
      case TyKind::Class:
      case TyKind::Enum:
      {
        std::string name;
        if (!typeName(t, name))
          return false;
        out = base(name);
        return true;
      }
      case TyKind::Pointer:
      case TyKind::LRef:
      case TyKind::RRef:
      {
        const Ty* to = t->inner;
        bool parenthesise = to && (to->kind == TyKind::Array || to->kind == TyKind::Function);
        std::string mark = t->kind == TyKind::Pointer ? "*" : t->kind == TyKind::LRef ? "&" : "&&";
        return type(to, marked(mark, qualifiersAfter ? cv : "", inner, parenthesise), out);
      }
      case TyKind::Array:
        return type(t->inner, inner + "[" + (t->count || t->isZeroBound() ? std::to_string(t->count) : std::string()) + "]", out);
      case TyKind::Function:
      {
        if (t->isCConvention())
          return fail("a C function's type as a template argument");
        std::string params;
        for (size_t i = 0; i < t->args.size(); ++i)
        {
          std::string one;
          if (!type(t->args[i], "", one))
            return false;
          params += (i ? ", " : "") + one;
        }
        if (t->variadic)
          params += t->args.empty() ? "..." : ", ...";
        std::string after = inner + "(" + params + ")";
        uint8_t q = t->memberQualifiers();
        if (q & (TypeTable::MemberConst | TypeTable::MemberVolatile))
          after += " " + qualifiers(q & TypeTable::MemberConst, q & TypeTable::MemberVolatile);
        if (q & TypeTable::MemberLValue)
          after += " &";
        if (q & TypeTable::MemberRValue)
          after += " &&";
        if (t->isNoexcept())
          after += " noexcept";
        return type(t->inner, after, out);
      }
      default:
        return fail("a template argument of a kind clang prints its own way (a lambda, a member pointer, a vector)");
    }
  }
};
}

auto GlobalScope::Impl::Walker::prettyFunctionText(const NameofExpr* n, std::string& why) -> std::string
{
  auto* f = const_cast<FunctionDecl*>(n->pretty);
  ClangText clang{impl.symbols, f->file, {}};
  auto failed = [&](const std::string& what)
  {
    clang.fail(what);
    why = clang.why;
    return std::string();
  };
  if (n->lambda && (n->nestedLambda || n->lambda->ownFunction))
    return failed("a lambda in another lambda or outside a function");
  if (f->flags & DF_Specialization)
    return failed("an explicit specialisation of a function template");
  // The class the function is a member of (out of line too); a friend defined in its class is its namespace's.
  Decl* cls = (f->flags & DF_Friend) ? nullptr : impl.owningClassOf(f);
  const Decl* around = cls;
  if (!around && (f->flags & DF_Friend))
  {
    around = f->parent;
    while (around && around->kind != NodeKind::NamespaceDecl)
      around = around->parent;
  }
  else if (!around)
    around = f->name.parts.size() > 1 ? (this->scope && this->scope->kind == ScopeKind::Namespace ? this->scope->owner : nullptr) : f->parent;
  if (f->name.parts.size() > 1 && !around)
    return failed("a function whose namespace the walk does not know");
  // The in-class declaration of an out-of-line member: its template parameters' names are the ones clang lists.
  FunctionDecl* declaration = impl.declarationOfDefinition(f);
  const FunctionDecl* named = declaration ? declaration : f;

  // The templates' parameters, outermost first: each class template's around the function, then the function's own (an
  // out-of-line member's definition declares them all again, in that order: its arguments are found by place).
  std::vector<Decl*> listed;
  for (const Decl* p = around; p; p = p->parent)
    if (p->kind == NodeKind::ClassDecl && !p->templateParams.empty() && (p->flags & DF_Specialization))
      return failed("a member of a partial specialisation");
  {
    std::vector<const Decl*> classes;
    for (const Decl* p = around; p; p = p->parent)
      if (p->kind == NodeKind::ClassDecl)
        classes.push_back(p);
    for (size_t i = classes.size(); i-- > 0;)
      for (Decl* tp : classes[i]->templateParams)
        listed.push_back(tp);
  }
  size_t classParams = listed.size();
  for (Decl* tp : named->templateParams)
    listed.push_back(tp);
  std::vector<const Ty*> args(listed.size(), nullptr);
  bool outOfLine = declaration || (cls && f->parent != cls);
  for (size_t i = 0; i < listed.size(); ++i)
  {
    const Ty* t = activeSubst ? activeSubst->find(listed[i]) : nullptr;
    if (!t && outOfLine && f->templateParams.size() == listed.size())
      t = activeSubst ? activeSubst->find(f->templateParams[i]) : nullptr;
    else if (!t && outOfLine && i >= classParams && f->templateParams.size() == listed.size() - classParams)
      t = activeSubst ? activeSubst->find(f->templateParams[i - classParams]) : nullptr;
    if (!t)
      return failed("a template's parameter the walk binds to nothing");
    args[i] = t;
  }
  if (n->lambda && !listed.empty())
    return failed("a lambda in a template's code");
  if (n->lambda && !n->lambda->templateParams.empty())
    return failed("a generic lambda");

  // The namespaces and classes around, a class template's instance with its arguments (`Box<int, 3>::`).
  size_t nextArg = 0;
  auto classText = [&](const Decl* c, std::string& out)
  {
    if (c->kind == NodeKind::EnumDecl)
    {
      out = clang.ownName(c);
      return !out.empty() || clang.fail("an unnamed enumeration's method");
    }
    auto* k = static_cast<const ClassDecl*>(c);
    if (k->isClosure || k->lambda)
      return clang.fail("a lambda's closure");
    out = clang.ownName(c);
    if (out.empty())
      return clang.fail("a member of an unnamed class");
    if (c->flags & DF_Specialization)
    {
      // `template<> struct Box<double>`: the arguments it is written with
      const NamePart& part = k->name.last();
      std::string written;
      QualifiedName one;
      one.parts = Span<NamePart>{const_cast<NamePart*>(&part), 1};
      if (!clang.name(one, written))
        return false;
      out = written;
      return true;
    }
    if (c->templateParams.empty())
      return true;
    std::string list;
    for (size_t i = 0; i < c->templateParams.size(); ++i, ++nextArg)
    {
      std::string one;
      if (nextArg >= args.size() || !clang.argument(args[nextArg], one, true))
        return clang.fail("a class template's argument");
      if (!one.empty())
        list += (list.empty() ? "" : ", ") + one;
    }
    out += "<" + list + ">";
    return true;
  };
  std::string qualified;
  if (!clang.path(around, classText, qualified))
    return failed(clang.why);

  // The function's own name, as `__func__`'s (the parser's functionNameText) but a conversion function's type in clang's spelling.
  const NamePart& own = f->name.last();
  std::string ownName;
  if (own.special == 0 && own.symbol != UINT32_MAX)
    ownName = std::string(impl.symbols.name(own.symbol));
  else if (own.special == 1 && own.symbol != UINT32_MAX)
    ownName = "~" + std::string(impl.symbols.name(own.symbol));
  else if (own.special == 2 && own.opToken)
    ownName = std::string("operator") +
              (own.opToken == uint32_t(P::LParen) ? "()" : own.opToken == uint32_t(P::LBracket) ? "[]" : std::string(punctuatorSpelling(P(own.opToken))));
  else if (own.special == 3 && own.convType)
  {
    std::string type;
    if (!clang.written(own.convType, "", "", type))
      return failed(clang.why);
    ownName = "operator " + type;
  }
  else
    return failed("a function of a name it does not know");

  std::string params;
  if (!clang.parameterList(f->params, f->flags & DF_Variadic, params))
    return failed(clang.why);

  if (n->lambda)
  {
    // `auto f(int)::(anonymous class)::operator()(const char *) const`: the function's name and its parameters, then the
    // closure's call operator (`auto` whatever its return type; `const` unless it is mutable).
    std::string lambdaParams;
    if (!clang.parameterList(n->lambda->params, false, lambdaParams))
      return failed(clang.why);
    return "auto " + qualified + ownName + "(" + params + ")::(anonymous class)::operator()(" + lambdaParams + ")" +
           (n->lambda->isMutable ? "" : " const");
  }

  std::string signature = qualified + ownName + "(" + params + ")";
  if ((f->flags & DF_Const) || (f->flags & DF_Volatile))
    signature += " " + ClangText::qualifiers(f->flags & DF_Const, f->flags & DF_Volatile);
  if (f->refQualifier != FunctionDecl::RefQualifier::None)
    signature += f->refQualifier == FunctionDecl::RefQualifier::LValue ? " &" : " &&";

  std::string out;
  if (f->flags & (DF_Constructor | DF_Destructor))
    out = signature;
  else if (own.special == 3)
  {
    if (!clang.written(own.convType, signature, "", out))
      return failed(clang.why);
  }
  else if (!clang.written(f->trailingReturn ? f->trailingReturn : f->returnType, signature, "", out))
    return failed(clang.why);

  // `static ` and `virtual ` (an override's, and a destructor's in a class whose base's is virtual, are virtual too)
  // (`override(condition)` alone: where the function overrides)
  auto virtualHere = [&](FunctionDecl* d)
  {
    if (!d->overrideCondition || saysVirtual(d) || !cls)
      return (d->flags & (DF_Virtual | DF_Override | DF_Final)) != 0;
    const Ty* self = activeSubst ? impl.substitute(impl.selfType(cls), *activeSubst) : impl.selfType(cls);
    return (d->flags & DF_Final) || (self && impl.virtualIn(d, self));
  };
  bool isVirtual = virtualHere(f) || (declaration && virtualHere(declaration));
  if (cls && !isVirtual && (f->flags & DF_Destructor))
  {
    const Ty* self = activeSubst ? impl.substitute(impl.selfType(cls), *activeSubst) : impl.selfType(cls);
    std::optional<bool> polymorphic = self ? impl.polymorphicClass(self) : std::nullopt;
    if (!polymorphic)
      return failed("a destructor whose class the walk does not know");
    isVirtual = *polymorphic;
  }
  if (cls && (f->flags & DF_Static))
    out = "static " + out;
  else if (cls && isVirtual)
    out = "virtual " + out;

  // `[T = int, N = 3]`: the parameters' names as their declarations give them (an out-of-line member's class's and the
  // declaration in it)
  std::string list;
  for (size_t i = 0; i < listed.size(); ++i)
  {
    auto* tp = static_cast<TemplateParamDecl*>(listed[i]);
    if (tp->name == UINT32_MAX)
      return failed("a template parameter with no name");
    std::string one;
    if (!clang.argument(args[i], one, false))
      return failed(clang.why);
    list += (list.empty() ? "" : ", ") + std::string(impl.symbols.name(tp->name)) + " = " + one;
  }
  if (!list.empty())
    out += " [" + list + "]";
  return out;
}
