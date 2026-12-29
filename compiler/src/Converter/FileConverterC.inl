// FileConverterC.inl: FileConverter's members: C's rules (--c-sources).
// Part of convert.cpp, included in struct FileConverter's body in Converter/FileConverter.hpp (a file of its own since 2026-11-05, moved without a change).

    // The declaration a type's name names: the one the library's files have, or where they have none, the typedef of a
    // macro's expansion at file scope (cMacroDeclared), else a system header's typedef, enumeration, struct or union of
    // the name (cSystemTypes: glibc's __rlimit_resource_t, X11's GC, `struct timeval` by its tag, "struct timeval").
    Decl* cNamedTypeDecl(const NamedType* n) const
    {
      if (n->resolved || n->name.global || n->name.typeQualifier || n->name.parts.size() != 1 ||
          n->name.parts[0].symbol == UINT32_MAX || n->name.parts[0].hasTemplateArgs)
        return n->resolved;
      std::string name(symbols.name(n->name.parts[0].symbol));
      // (a typedef that a macro's expansion declares at file scope: SDL_x11dyn.h's SDL_X11_SYM's SDL_DYNX11FN_##fn)
      Decl* declared = n->elaborated ? nullptr : cMacroDeclared(name);
      if (declared && declared->kind == NodeKind::VariableDecl && (declared->flags & DF_Typedef))
        return declared;
      if (!cSystemTypes)
        return nullptr;
      auto found = cSystemTypes->find((n->elaborated ? "struct " : "") + name);
      return found != cSystemTypes->end() ? found->second : nullptr;
    }
    // The enumeration of a system header that the name of a C expression's enumerator is in, where the library's files
    // declare nothing of the name (cSystemEnumerators: PulseAudio's PA_SUBSCRIPTION_MASK_SINK), or null.
    const EnumDecl* cSystemEnumeration(const Expr* e) const
    {
      if (!e || e->kind != NodeKind::NameExpr || !cSystemEnumerators)
        return nullptr;
      auto* name = static_cast<const NameExpr*>(e);
      if (name->resolved || name->name.global || name->name.parts.size() != 1 || name->name.parts[0].symbol == UINT32_MAX)
        return nullptr;
      auto found = cSystemEnumerators->find(std::string(symbols.name(name->name.parts[0].symbol)));
      return found != cSystemEnumerators->end() ? found->second : nullptr;
    }
    // The type a typedef names, followed through typedefs; const and volatile kept.
    Type* cUnaliased(Type* t, int depth = 0) const
    {
      while (t && depth++ < 16)
      {
        if (t->kind != NodeKind::NamedType)
          return t;
        Decl* d = cNamedTypeDecl(static_cast<NamedType*>(t));
        if (d && d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef))
          t = static_cast<VariableDecl*>(d)->type;
        else if (d && d->kind == NodeKind::UsingAliasDecl)
          t = static_cast<UsingAliasDecl*>(d)->type;
        else
          return t;
      }
      return t;
    }
    static Type* cWithoutQualifiers(Type* t)
    {
      while (t && t->kind == NodeKind::ConstType)
        t = static_cast<ConstType*>(t)->inner;
      return t;
    }
    // The type t names without its const and volatile, through the typedefs on either side of them: OpenSSL's `static
    // const OSSL_ITEM map[] = { { 1, "explicit" } };` is of a const OSSL_ITEM, the typedef of a struct whose `void *ptr`
    // the string is given to, and a typedef's type may be const itself (`typedef const char *str; const str s;`).
    Type* cBare(Type* t) const
    {
      for (int depth = 0; t && depth < 16; ++depth)
      {
        Type* bare = cWithoutQualifiers(cUnaliased(t));
        if (bare == t)
          return t;
        t = bare;
      }
      return t;
    }
    // Whether t is a pointer to void (const or not), or to an object type other than void.
    bool cIsVoidPointer(Type* t) const
    {
      t = cBare(t);
      if (!t || t->kind != NodeKind::PointerType)
        return false;
      Type* pointee = cBare(static_cast<PointerType*>(t)->pointee);
      return pointee && pointee->kind == NodeKind::BuiltinType && static_cast<BuiltinType*>(pointee)->keyword == Kw::void_;
    }
    bool cIsObjectPointer(Type* t) const
    {
      Type* bare = cBare(t);
      if (!bare || bare->kind != NodeKind::PointerType || cIsVoidPointer(t))
        return false;
      Type* pointee = cBare(static_cast<PointerType*>(bare)->pointee);
      return pointee && pointee->kind != NodeKind::FunctionType;
    }
    bool cIsFunctionPointer(Type* t) const
    {
      Type* bare = cBare(t);
      if (!bare || bare->kind != NodeKind::PointerType)
        return false;
      Type* pointee = cBare(static_cast<PointerType*>(bare)->pointee);
      return pointee && pointee->kind == NodeKind::FunctionType;
    }
    // Whether a C expression is a pointer to a function: functionPointer (its type is a pointer to one), or a function's
    // name (`compare_ints`, `&compare_ints`).
    static bool cIsFunctionAddress(Expr* value, bool functionPointer)
    {
      if (functionPointer || !value)
        return functionPointer;
      while (value->kind == NodeKind::ParenExpr)
        value = static_cast<ParenExpr*>(value)->inner;
      if (value->kind == NodeKind::UnaryExpr && !static_cast<UnaryExpr*>(value)->isKeyword &&
          !static_cast<UnaryExpr*>(value)->postfix && P(static_cast<UnaryExpr*>(value)->op) == P::Amp)
        for (value = static_cast<UnaryExpr*>(value)->operand; value->kind == NodeKind::ParenExpr;)
          value = static_cast<ParenExpr*>(value)->inner;
      return value->kind == NodeKind::NameExpr && static_cast<NameExpr*>(value)->resolved &&
             static_cast<NameExpr*>(value)->resolved->kind == NodeKind::FunctionDecl;
    }
    // A type as kpp source: what a cast to it writes. Empty for a type this does not spell (a
    // function pointer).
    std::string cSpelling(Type* t) const
    {
      if (!t)
        return "";
      switch (t->kind)
      {
        case NodeKind::BuiltinType:
        {
          auto* b = static_cast<BuiltinType*>(t);
          std::string s = b->isUnsigned ? "unsigned " : b->isSigned ? "signed " : "";
          for (int i = 0; i < b->longCount; ++i)
            s += "long ";
          if (b->keyword != Kw::int_ || s.empty())
            s += std::string(keywordSpelling(b->keyword));
          else
            s.pop_back();
          return s;
        }
        case NodeKind::NamedType:
        {
          const QualifiedName& name = static_cast<NamedType*>(t)->name;
          std::string s = name.global ? "::" : "";
          for (size_t i = 0; i < name.parts.size(); ++i)
          {
            if (name.parts[i].hasTemplateArgs || name.parts[i].symbol == UINT32_MAX)
              return "";
            std::string part(symbols.name(name.parts[i].symbol));
            s += (i ? "::" : "") + part + (lookupKeyword(part) != UINT32_MAX ? "_" : ""); // (renamed as the C names are)
          }
          // (C: one of this file's aliases that another file declares too, by its name here, fileAliasRenames': ml_kem_kmgmt.c's
          // and mlx_kmgmt.c's `typedef struct { ... } PROV_ML_KEM_GEN_CTX;`, each PROV_ML_KEM_GEN_CTXOf its file, which the
          // cast of `PROV_ML_KEM_GEN_CTX *gctx = vgctx;` spelled with C's name, "not declared")
          if (in.c && name.parts.size() == 1 && !name.global)
            if (auto renamed = fileAliasRenames.find(s); renamed != fileAliasRenames.end())
              return renamed->second;
          // (a scoped library's type, qualified as the code's uses are: minizip's `(const zlib::Bytef*)buf`)
          if (name.parts.size() == 1 && !name.global && scopedLibraryNames)
            if (auto library = scopedLibraryNames->find(s); library != scopedLibraryNames->end())
              s = library->second + "::" + s;
          return s;
        }
        case NodeKind::PointerType:
        {
          std::string pointee = cSpelling(static_cast<PointerType*>(t)->pointee);
          return pointee.empty() ? "" : pointee + "*";
        }
        case NodeKind::ConstType:
        {
          // (a const pointer's const goes after its `*`: `T* const`, where `const T*` is a pointer to const)
          auto* c = static_cast<ConstType*>(t);
          std::string inner = cSpelling(c->inner);
          if (inner.empty())
            return "";
          std::string qualifiers = std::string(c->isConst ? "const " : "") + (c->isVolatile ? "volatile " : "");
          if (c->inner && c->inner->kind == NodeKind::PointerType)
            return qualifiers.empty() ? inner : inner + " " + qualifiers.substr(0, qualifiers.size() - 1);
          return qualifiers + inner;
        }
        default: return "";
      }
    }
    // Whether a macro's body is C's null pointer as a cast of 0 to void* (`((void*)0)`, `(void *) 0`).
    static bool cNullPointerCast(const std::string& body)
    {
      std::string compact;
      for (char c : body)
        if (c != ' ' && c != '\t')
          compact += c;
      return compact == "((void*)0)" || compact == "(void*)0";
    }
    // Whether name is a library's object-like macro whose body is C's null pointer as a cast of 0 to void* (vulkan_core.h's
    // `#define VK_NULL_HANDLE ((void*)0)`): not a system header's, which kpp's C import has, and which another platform
    // defines otherwise (glibc's RTLD_DEFAULT is ((void *) 0), FreeBSD's ((void *) -2)).
    bool cLibraryNullPointer(const std::string& name) const
    {
      if (!preprocessed)
        return false;
      auto macro = preprocessed->defined.find(name);
      return macro != preprocessed->defined.end() && cNullPointerCast(macro->second) && !preprocessed->systemDefined.count(name);
    }
    // The C library's functions that return void*.
    static bool cReturnsVoidPointer(std::string_view name)
    {
      static const std::set<std::string_view> names = {"malloc", "calloc", "realloc", "aligned_alloc", "_aligned_malloc",
                                                       "_aligned_realloc", "_recalloc", "memchr", "memcpy", "memmove",
                                                       "memset", "bsearch", "alloca", "_alloca", "_malloca"};
      return names.count(name) != 0;
    }
    // The declared type of what d names: a variable's, a parameter's, a data member's.
    static Type* cDeclType(Decl* d)
    {
      if (!d)
        return nullptr;
      if (d->kind == NodeKind::VariableDecl && !(d->flags & DF_Typedef))
        return static_cast<VariableDecl*>(d)->type;
      if (d->kind == NodeKind::ParamDecl)
        return static_cast<ParamDecl*>(d)->type;
      return nullptr;
    }
    // Whether d declares a type: a typedef, a struct, a union, an enumeration. A name of an expression the parse took
    // for one is a macro's of this file where another file of the program has the type (the parse has one scope for
    // the program, as kpp has): OpenSSL's tls-provider.c `#define ALGORITHM "XOR"`, the string it gives an OSSL_PARAM's
    // `void *data` (`OSSL_PARAM_utf8_string(OSSL_CAPABILITY_TLS_GROUP_ALG, ALGORITHM, sizeof(ALGORITHM))`), where
    // property.c has `typedef struct { ... } ALGORITHM;`.
    static bool cDeclaresType(const Decl* d)
    {
      return d && (d->kind == NodeKind::ClassDecl || d->kind == NodeKind::EnumDecl ||
                   d->kind == NodeKind::UsingAliasDecl ||
                   (d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef)));
    }
    // What a call calls: its callee without parentheses, and a comma expression's right operand, its value in C: `(e,
    // f)(...)` calls f, as OpenSSL's radix tests do through a macro (cFunctionOfMacroUse).
    static Expr* cCalled(Expr* callee)
    {
      for (;;)
        if (callee->kind == NodeKind::ParenExpr)
          callee = static_cast<ParenExpr*>(callee)->inner;
        else if (auto* comma = callee->kind == NodeKind::BinaryExpr ? static_cast<BinaryExpr*>(callee) : nullptr;
                 comma && !comma->isKeyword && comma->op == uint32_t(P::Comma) && comma->rhs)
          callee = comma->rhs;
        else
          return callee;
    }
    // C: the struct or union this file defines at file scope of d's tag, where d is another file's definition of it (the
    // parse has one scope for the program, and takes one of them, C's translation unit its own): OpenSSL's
    // decoder_meth.c, encoder_meth.c and store_meth.c each define a struct do_one_data_st, whose user_fn takes an
    // OSSL_DECODER*, an OSSL_ENCODER* and an OSSL_STORE_LOADER*; encoder_meth.c's `data->user_fn(method, ...)` of a void*
    // method cast it to decoder_meth.c's OSSL_DECODER*. Null where this file defines none of the tag, or d is its own.
    mutable std::map<uint32_t, ClassDecl*> cOwnStructs; // (by the tag's symbol, read at the first use)
    mutable bool cOwnStructsRead = false;
    ClassDecl* cOwnStructFor(Decl* d) const
    {
      if (!d || d->kind != NodeKind::ClassDecl || !in.c || !in.parsed)
        return nullptr;
      auto* c = static_cast<ClassDecl*>(d);
      if (c->name.parts.size() != 1 || c->name.global || c->name.last().symbol == UINT32_MAX)
        return nullptr;
      if (!cOwnStructsRead)
      {
        cOwnStructsRead = true;
        for (Decl* top : in.parsed->decls)
          if (top->kind == NodeKind::ClassDecl)
            if (auto* own = static_cast<ClassDecl*>(top); own->isDefinition && own->name.parts.size() == 1 && !own->name.global &&
                                                          own->name.last().symbol != UINT32_MAX)
              cOwnStructs.emplace(own->name.last().symbol, own);
      }
      auto found = cOwnStructs.find(c->name.last().symbol);
      return found == cOwnStructs.end() || found->second == c ? nullptr : found->second;
    }
    // C: the function of a name this file declares at file scope (as cOwnStructFor, the parse takes one of the program's,
    // C's translation unit its own): OpenSSL's null_prov.c and cipher_null.c each define a static null_final, of
    // (unsigned char *, NULLMD_CTX *) and of (void *, unsigned char *, size_t *, size_t), and null_prov.c's
    // `null_final(out, ctx)` of a void* ctx was cast to cipher_null.c's unsigned char*; argon2.c's, scrypt.c's and
    // ecx_kmgmt.c's set_property_query take a KDF_ARGON2*, a KDF_SCRYPT* and an ECX_KEY*, and the parse resolved
    // `set_property_query(ctx, p->data)` to none of them, its void* data given to their const char* unconverted. Null
    // where this file declares none of the name.
    mutable std::map<std::string, FunctionDecl*, std::less<>> cOwnFunctions; // (by name, read at the first use)
    mutable bool cOwnFunctionsRead = false;
    FunctionDecl* cOwnFunction(std::string_view name) const
    {
      if (!in.c || !in.parsed)
        return nullptr;
      if (!cOwnFunctionsRead)
      {
        cOwnFunctionsRead = true;
        for (Decl* top : in.parsed->decls)
          if (top->kind == NodeKind::FunctionDecl)
            if (auto* f = static_cast<FunctionDecl*>(top); f->name.parts.size() == 1 && !f->name.global && f->name.last().symbol != UINT32_MAX)
              cOwnFunctions.emplace(std::string(symbols.name(f->name.last().symbol)), f);
      }
      auto found = cOwnFunctions.find(name);
      return found == cOwnFunctions.end() ? nullptr : found->second;
    }
    // f, or the function of its name this file declares where f is another file's (cOwnFunction).
    FunctionDecl* cOwnFunctionFor(FunctionDecl* f) const
    {
      if (!f || f->name.parts.size() != 1 || f->name.global || f->name.last().symbol == UINT32_MAX)
        return f;
      FunctionDecl* own = cOwnFunction(symbols.name(f->name.last().symbol));
      return own ? own : f;
    }
    // The function of its name this file declares, where a call's callee is a function that the parse took for one
    // declared through its type's alias, another file's (cOwnFunction): cipher_null.c's `static OSSL_FUNC_cipher_final_fn
    // null_final;`, a variable of a function type to the parse, for null_prov.c's own null_final, whose `null_final(out,
    // ctx)` gave its void* ctx to cipher_null.c's unsigned char *out. Null otherwise.
    FunctionDecl* cOwnFunctionDeclaredByType(Expr* callee) const
    {
      if (callee->kind != NodeKind::NameExpr)
        return nullptr;
      auto* name = static_cast<NameExpr*>(callee);
      if (!name->resolved || name->resolved->kind != NodeKind::VariableDecl || name->name.parts.size() != 1 || name->name.global ||
          name->name.parts[0].symbol == UINT32_MAX)
        return nullptr;
      Type* type = cBare(static_cast<VariableDecl*>(name->resolved)->type);
      if (!type || type->kind != NodeKind::FunctionType)
        return nullptr;
      return cOwnFunction(symbols.name(name->name.parts[0].symbol));
    }
    // The member named `member` of the struct or union t (a pointer to it with ->), or null: of the library's, or of a
    // system header's (cNamedTypeDecl: PulseAudio's pa_sample_spec, whose format is a pa_sample_format_t).
    Decl* cMemberOf(Type* t, uint32_t member, bool arrow, bool* ofOwnStruct = nullptr) const
    {
      t = cBare(t);
      if (arrow)
      {
        if (!t || (t->kind != NodeKind::PointerType && t->kind != NodeKind::ArrayType))
          return nullptr;
        t = cBare(t->kind == NodeKind::PointerType ? static_cast<PointerType*>(t)->pointee : static_cast<ArrayType*>(t)->element);
      }
      if (!t || t->kind != NodeKind::NamedType)
        return nullptr;
      Decl* d = cNamedTypeDecl(static_cast<NamedType*>(t));
      // (a struct each driver completes: the completion this file sees, as C's file does, whichever one the parse found)
      if (const CDriverTag* tag = cDriverTagNamed(static_cast<NamedType*>(t)))
      {
        d = tag->completion;
        if (ofOwnStruct)
          *ofOwnStruct = true;
      }
      else if (ClassDecl* own = cOwnStructFor(d))
      {
        d = own;
        if (ofOwnStruct)
          *ofOwnStruct = true;
      }
      if (!d || d->kind != NodeKind::ClassDecl)
        return nullptr;
      std::function<Decl*(ClassDecl*)> find = [&](ClassDecl* c) -> Decl*
      {
        for (Decl* m : c->members)
        {
          if (m->kind == NodeKind::VariableDecl && !static_cast<VariableDecl*>(m)->name.empty() && static_cast<VariableDecl*>(m)->name.last().symbol == member)
            return m;
          if (m->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(m)->name.empty()) // an anonymous struct or union's members
            if (Decl* inner = find(static_cast<ClassDecl*>(m)))
              return inner;
        }
        return nullptr;
      };
      return find(static_cast<ClassDecl*>(d));
    }
    // The member of t spelled member (cMemberOf's, by a name that a macro's body spells), or null.
    Decl* cMemberSpelled(Type* t, std::string_view member, bool arrow) const
    {
      for (uint32_t id = 0; id < symbols.size(); ++id)
        if (symbols.name(id) == member)
          return cMemberOf(t, id, arrow);
      return nullptr;
    }
    // C: the struct of cDriverTags (a struct each driver of the library completes in its own files) that a type names, or
    // null.
    const CDriverTag* cDriverTagNamed(const NamedType* n) const
    {
      if (!cDriverTags || cDriverTags->empty() || n->name.parts.size() != 1 || n->name.parts[0].symbol == UINT32_MAX)
        return nullptr;
      auto tag = cDriverTags->find(std::string(symbols.name(n->name.parts[0].symbol)));
      return tag != cDriverTags->end() ? &tag->second : nullptr;
    }
    // The struct of cDriverTags that a pointer type points to, through typedefs (`SDL_WindowData *`, `struct
    // joystick_hwdata *`) and through pointers to pointers (OpenSSL's `OSSL_RECORD_LAYER **retrl`), or empty. levels:
    // the pointers that lead to it, 1 for `SDL_WindowData *`, 2 for `OSSL_RECORD_LAYER **`.
    std::string cDriverTagPointee(Type* t, int* levels = nullptr) const
    {
      if (!cDriverTags || cDriverTags->empty())
        return {};
      t = cBare(t);
      if (!t || t->kind != NodeKind::PointerType)
        return {};
      Type* pointee = static_cast<PointerType*>(t)->pointee;
      int pointers = 1;
      for (int depth = 0; depth < 16; ++depth)
      {
        pointee = cWithoutQualifiers(pointee);
        if (pointee && pointee->kind == NodeKind::PointerType)
        {
          pointee = static_cast<PointerType*>(pointee)->pointee;
          ++pointers;
          continue;
        }
        if (!pointee || pointee->kind != NodeKind::NamedType)
          return {};
        auto* named = static_cast<NamedType*>(pointee);
        if (cDriverTagNamed(named))
        {
          if (levels)
            *levels = pointers;
          return std::string(symbols.name(named->name.parts[0].symbol));
        }
        Decl* d = named->resolved;
        if (!d || d->kind != NodeKind::VariableDecl || !(d->flags & DF_Typedef))
          return {};
        pointee = static_cast<VariableDecl*>(d)->type;
      }
      return {};
    }
    // Whose a pointer to a struct of cDriverTags is where a driver's code has it: the core's, a declaration in a file that
    // sees no driver's definition of it (SDL_Window's `SDL_WindowData *internal`, read as `window->internal`; a core
    // function's result), or this file's driver's (any other here: a local, a parameter, a cast, a member of the driver's
    // own structs). The two are one type in C, two in kpp. None: no such pointer. levelsOut: the pointers that lead to
    // the struct (cDriverTagPointee's levels).
    enum class CDriverSide { None, Core, Driver };
    CDriverSide cDriverSideOf(Expr* e, std::string* tagOut = nullptr, int* levelsOut = nullptr)
    {
      if (!e || !cDriverTags || cDriverTags->empty())
        return CDriverSide::None;
      while (e->kind == NodeKind::ParenExpr)
        e = static_cast<ParenExpr*>(e)->inner;
      // (an assignment's is its left side's, whose value it is: SDL_pulseaudio.c's `h = device->hidden = (struct
      // SDL_PrivateAudioData *)SDL_calloc(...)` gives its driver's h the core's pointer)
      if (auto* assign = e->kind == NodeKind::BinaryExpr ? static_cast<BinaryExpr*>(e) : nullptr;
          assign && !assign->isKeyword && P(assign->op) == P::Assign)
        return cDriverSideOf(assign->lhs, tagOut, levelsOut);
      // (a conditional's is its values': the core's where one is and the other is none, X11's `SDL_WindowData
      // *parent_data = parent ? parent->internal : NULL;`; none where they differ)
      if (e->kind == NodeKind::ConditionalExpr)
      {
        auto* c = static_cast<ConditionalExpr*>(e);
        std::string thenTag, elseTag;
        int thenLevels = 0, elseLevels = 0;
        CDriverSide thenSide = cDriverSideOf(c->then ? c->then : c->cond, &thenTag, &thenLevels),
                    elseSide = cDriverSideOf(c->else_, &elseTag, &elseLevels);
        if (thenSide != CDriverSide::None && elseSide != CDriverSide::None &&
            (thenSide != elseSide || thenTag != elseTag || thenLevels != elseLevels))
          return CDriverSide::None;
        if (tagOut)
          *tagOut = thenSide != CDriverSide::None ? thenTag : elseTag;
        if (levelsOut)
          *levelsOut = thenSide != CDriverSide::None ? thenLevels : elseLevels;
        return thenSide != CDriverSide::None ? thenSide : elseSide;
      }
      Decl* d = nullptr;
      Type* type = nullptr;
      // (an address, `&x`, is x's: a driver's own struct, OpenSSL's bio_core_test.c `OSSL_CORE_BIO corebio;` given as
      // `&corebio` to the core's `BIO_new_from_core_bio(OSSL_LIB_CTX *, OSSL_CORE_BIO *)`, the driver's; a member of
      // the core's that points to the struct, the core's)
      auto* address = e->kind == NodeKind::UnaryExpr ? static_cast<UnaryExpr*>(e) : nullptr;
      if (address && !address->isKeyword && !address->postfix && P(address->op) == P::Amp)
      {
        Expr* operand = address->operand;
        while (operand && operand->kind == NodeKind::ParenExpr)
          operand = static_cast<ParenExpr*>(operand)->inner;
        if (operand && operand->kind == NodeKind::NameExpr)
          d = static_cast<NameExpr*>(operand)->resolved;
        else if (operand && operand->kind == NodeKind::MemberExpr)
        {
          auto* m = static_cast<MemberExpr*>(operand);
          if (m->member.parts.size() == 1)
            d = cMemberOf(cTypeOf(m->base), m->member.parts[0].symbol, m->op == P::Arrow);
          if (!d)
            d = m->resolved;
        }
        type = cTypeOf(e);
      }
      else if (e->kind == NodeKind::NameExpr)
        type = cDeclType(d = static_cast<NameExpr*>(e)->resolved);
      else if (e->kind == NodeKind::MemberExpr)
      {
        auto* m = static_cast<MemberExpr*>(e);
        if (m->member.parts.size() == 1)
          d = cMemberOf(cTypeOf(m->base), m->member.parts[0].symbol, m->op == P::Arrow);
        type = cDeclType(d ? d : (d = m->resolved));
      }
      else if (e->kind == NodeKind::CallExpr)
      {
        Expr* callee = cCalled(static_cast<CallExpr*>(e)->callee);
        if (callee->kind == NodeKind::NameExpr && static_cast<NameExpr*>(callee)->resolved &&
            static_cast<NameExpr*>(callee)->resolved->kind == NodeKind::FunctionDecl)
          type = static_cast<FunctionDecl*>(d = static_cast<NameExpr*>(callee)->resolved)->returnType;
        else
          type = cTypeOf(e);
      }
      else
        type = cTypeOf(e);
      int levels = 0;
      std::string tag = cDriverTagPointee(type, &levels);
      if (tag.empty())
        return CDriverSide::None;
      if (tagOut)
        *tagOut = tag;
      if (levelsOut)
        *levelsOut = levels;
      return d && cDeclOfTheCore(d, tag) ? CDriverSide::Core : CDriverSide::Driver;
    }
    // Whether a declaration is in a file that sees another definition of the struct tag than this file's driver's: the
    // core's, which sees none.
    bool cDeclOfTheCore(const Decl* d, const std::string& tag) const
    {
      if (!cDeclFiles || !cDriverTagDefiners)
        return false;
      auto file = cDeclFiles->find(d);
      auto definers = cDriverTagDefiners->find(tag);
      return file != cDeclFiles->end() && definers != cDriverTagDefiners->end() &&
             definers->second[file->second] != cDriverTags->at(tag).definer;
    }
    // A pointer type as a cast to it writes it on a side: this file's driver's struct by its name here (x11_SDL_WindowData),
    // the core's by the struct's own (inserted text, which no rename reaches).
    std::string cDriverSpelling(Type* t, CDriverSide side) const
    {
      std::string spelled = cSpelling(t);
      std::string tag = side == CDriverSide::Core ? std::string() : cDriverTagPointee(t);
      if (tag.empty() || spelled.empty())
        return spelled;
      auto renamed = [&](const std::string& name, const std::string& to)
      {
        for (size_t at = spelled.find(name); at != std::string::npos; at = spelled.find(name, at + 1))
          if ((at == 0 || !isIdentChar(spelled[at - 1])) &&
              (at + name.size() == spelled.size() || !isIdentChar(spelled[at + name.size()])))
          {
            spelled.replace(at, name.size(), to);
            return true;
          }
        return false;
      };
      if (renamed(tag, cDriverTags->at(tag).renamed))
        return spelled;
      // (spelled by the core's typedef of the struct, which this driver's files name renamed too, cDriverTagAliases:
      // OpenSSL's quic_tls.c `OSSL_RECORD_LAYER *rl = OPENSSL_zalloc(sizeof(*rl));` casts to quic_ossl_record_layer_st*)
      if (cDriverTagAliases && cStaticRenames)
        for (const std::string& alias : *cDriverTagAliases)
          if (auto to = cStaticRenames->find(alias); to != cStaticRenames->end() && renamed(alias, to->second))
            break;
      return spelled;
    }
    // The struct of cDriverTags that a type names, through pointers, arrays, const and typedefs (OpenSSL's `OSSL_RECORD_LAYER
    // **retrl`), or empty.
    std::string cDriverTagMentioned(Type* t) const
    {
      if (!cDriverTags || cDriverTags->empty())
        return {};
      for (int depth = 0; t && depth < 32; ++depth)
      {
        if (t->kind == NodeKind::ConstType)
          t = static_cast<ConstType*>(t)->inner;
        else if (t->kind == NodeKind::PointerType)
          t = static_cast<PointerType*>(t)->pointee;
        else if (t->kind == NodeKind::ArrayType)
          t = static_cast<ArrayType*>(t)->element;
        else if (t->kind == NodeKind::NamedType)
        {
          auto* named = static_cast<NamedType*>(t);
          if (cDriverTagNamed(named))
            return std::string(symbols.name(named->name.parts[0].symbol));
          Decl* d = named->resolved;
          if (!d || d->kind != NodeKind::VariableDecl || !(d->flags & DF_Typedef))
            return {};
          t = static_cast<VariableDecl*>(d)->type;
        }
        else
          return {};
      }
      return {};
    }
    // The struct of cDriverTags whose pointer a function of this file's driver takes or returns where member, a pointer
    // to a function of the core's declaration, has the core's struct: value names the function (OpenSSL's record layer
    // methods, tls_common.c's `const OSSL_RECORD_METHOD ossl_tls_record_method = { tls_new_record_layer, tls_free, ...
    // }`, functions of the methods' OSSL_RECORD_LAYER given to recordmethod.h's pointers, whose OSSL_RECORD_LAYER is the
    // core's). C's translation unit has one struct of the name, kpp names each driver's apart. Empty where it is not so.
    std::string cDriverFunctionForTheCore(Expr* value, const Decl* member) const
    {
      while (value && value->kind == NodeKind::ParenExpr)
        value = static_cast<ParenExpr*>(value)->inner;
      if (!value || value->kind != NodeKind::NameExpr || !static_cast<NameExpr*>(value)->resolved ||
          static_cast<NameExpr*>(value)->resolved->kind != NodeKind::FunctionDecl || !member ||
          member->kind != NodeKind::VariableDecl || !cIsFunctionPointer(static_cast<const VariableDecl*>(member)->type))
        return {};
      auto* f = static_cast<FunctionDecl*>(static_cast<NameExpr*>(value)->resolved);
      std::string tag = cDriverTagMentioned(f->returnType);
      for (size_t a = 0; a < f->params.size() && tag.empty(); ++a)
        if (f->params[a]->kind == NodeKind::ParamDecl)
          tag = cDriverTagMentioned(static_cast<ParamDecl*>(f->params[a])->type);
      return !tag.empty() && !cDeclOfTheCore(f, tag) && cDeclOfTheCore(member, tag) ? tag : std::string();
    }
    // The last token of an expression that ends in a name or a bracket (a name, a member, a call, an index, a parenthesized
    // expression), or UINT32_MAX.
    uint32_t cLastToken(Expr* e) const
    {
      auto closing = [&](uint32_t open) -> uint32_t
      {
        int depth = 0;
        for (uint32_t i = open; i < toks.size(); ++i)
          if (toks[i].is(P::LParen) || toks[i].is(P::LBracket))
            ++depth;
          else if ((toks[i].is(P::RParen) || toks[i].is(P::RBracket)) && --depth == 0)
            return i;
        return UINT32_MAX;
      };
      switch (e->kind)
      {
        case NodeKind::NameExpr: return static_cast<NameExpr*>(e)->name.parts.size() == 1 ? e->token : UINT32_MAX;
        case NodeKind::ParenExpr: return e->token < toks.size() && toks[e->token].is(P::LParen) ? closing(e->token) : UINT32_MAX;
        case NodeKind::MemberExpr:
        {
          uint32_t base = cLastToken(static_cast<MemberExpr*>(e)->base);
          return base + 2 < toks.size() && (toks[base + 1].is(P::Arrow) || toks[base + 1].is(P::Dot)) &&
                 toks[base + 2].getKind() == TokenKind::Identifier ? base + 2 : UINT32_MAX;
        }
        case NodeKind::CallExpr:
        {
          uint32_t callee = cLastToken(static_cast<CallExpr*>(e)->callee);
          return callee + 1 < toks.size() && toks[callee + 1].is(P::LParen) ? closing(callee + 1) : UINT32_MAX;
        }
        case NodeKind::IndexExpr:
        {
          uint32_t base = cLastToken(static_cast<IndexExpr*>(e)->base);
          return base + 1 < toks.size() && toks[base + 1].is(P::LBracket) ? closing(base + 1) : UINT32_MAX;
        }
        default: return UINT32_MAX;
      }
    }
    // A pointer of the core's to a struct of cDriverTags where this file's driver's code goes through it, the base of
    // `->` or `[]`: cast to the driver's struct, `((x11_SDL_WindowData *)window->internal)->xwindow`.
    void cDriverBaseCast(Expr* base)
    {
      std::string tag;
      int levels = 0;
      if (cDriverSideOf(base, &tag, &levels) != CDriverSide::Core || levels != 1)
        return;
      uint32_t first = cFirstToken(base), last = cLastToken(base);
      if (last == UINT32_MAX || first >= toks.size())
        return; // (kpp's error then: the core's struct, declared and not defined, has no members)
      cInsertOuter(toks[first].offset, "((" + cDriverTags->at(tag).renamed + " *)");
      cInsertClosing(toks[last].offset + toks[last].length, ")");
      counts.add("pointers of the core to a struct each driver defines cast to the driver's where it reads its members (C)");
    }
    // `*p` of such a pointer of the core's (`sizeof(*window->internal)`): the driver's struct,
    // `sizeof(*(x11_SDL_WindowData *)window->internal)`.
    void cDriverDerefCast(Expr* operand)
    {
      std::string tag;
      int levels = 0;
      if (cDriverSideOf(operand, &tag, &levels) != CDriverSide::Core || levels != 1)
        return;
      cWriteCast(operand, cDriverTags->at(tag).renamed + " *",
                 "pointers of the core to a struct each driver defines cast to the driver's where it reads its members (C)");
    }
    // A cast's operand, a postfix expression, that now starts with a cast of its own, put at its first token (cDriverBaseCast:
    // `(NativeDisplayType)_this->internal->gbm_dev`, `_this->internal` the core's SDL_VideoData): `(T)((U *)x)->m` is
    // `(T)(x)` followed by `->` to kpp, which reads it as C++ does and refuses it ("is a cast of the whole postfix
    // expression in C++"). The operand gets parentheses of its own, as parenthesizeCastOperand gives C's: `(T)(((U *)x)->m)`.
    void cParenthesizedCastOperand(Expr* operand)
    {
      if (!cDriverTags || cDriverTags->empty() ||
          (operand->kind != NodeKind::MemberExpr && operand->kind != NodeKind::IndexExpr && operand->kind != NodeKind::CallExpr))
        return;
      uint32_t first = cFirstToken(operand), last = cLastToken(operand);
      if (first >= toks.size() || last == UINT32_MAX)
        return;
      uint32_t at = toks[first].offset;
      if (std::none_of(edits.begin(), edits.end(), [&](const Edit& e) { return e.offset == at && e.text.rfind("((", 0) == 0; }))
        return;
      cInsertOuter(at, "(");
      cInsertClosing(endOffset(last), ")");
      counts.add("C casts of postfix expressions parenthesized");
    }
    // A pointer value given to a pointer of the other side (cDriverSideOf): cast to it, as C's one type takes it, a
    // pointer to such a pointer too (OpenSSL's tls13encryptiontest.c, whose `OSSL_RECORD_LAYER *wrl` is the record layer
    // methods' struct, gives `&wrl` to the core's `new_record_layer(..., OSSL_RECORD_LAYER **retrl)`). Whether it was.
    bool cDriverValueCast(Expr* value, Type* target, CDriverSide targetSide)
    {
      int valueLevels = 0, targetLevels = 0;
      std::string valueTag, targetTag = cDriverTagPointee(target, &targetLevels);
      CDriverSide valueSide = cDriverSideOf(value, &valueTag, &valueLevels);
      if (valueSide == CDriverSide::None || targetSide == CDriverSide::None || valueSide == targetSide || valueTag != targetTag ||
          valueLevels != targetLevels)
        return false;
      cWriteCast(value, cDriverSpelling(cWithoutQualifiers(target), targetSide), cDriverCastLabel);
      return true;
    }
    static constexpr const char* cDriverCastLabel =
      "pointers to a struct each driver defines given from the core's declarations to a driver's or back, cast (C)";
    // Two such pointers compared, one the core's and one the driver's: the core's cast to the driver's.
    void cDriverComparison(Expr* a, Expr* b)
    {
      std::string tagA, tagB;
      int levelsA = 0, levelsB = 0;
      CDriverSide sideA = cDriverSideOf(a, &tagA, &levelsA), sideB = cDriverSideOf(b, &tagB, &levelsB);
      if (sideA == CDriverSide::None || sideB == CDriverSide::None || sideA == sideB || tagA != tagB || levelsA != 1 ||
          levelsB != 1)
        return;
      cWriteCast(sideA == CDriverSide::Core ? a : b, cDriverTags->at(tagA).renamed + " *", cDriverCastLabel);
    }
    // The type a C function or variable of a function pointer type returns when called, or null.
    Type* cResultOfDecl(Decl* d) const
    {
      if (d && d->kind == NodeKind::FunctionDecl)
        return static_cast<FunctionDecl*>(d)->returnType;
      Type* f = cBare(cDeclType(d));
      if (f && f->kind == NodeKind::PointerType)
        f = cBare(static_cast<PointerType*>(f)->pointee);
      return f && f->kind == NodeKind::FunctionType ? static_cast<FunctionType*>(f)->result : nullptr;
    }
    // The function a function-like macro's body calls where the body is that call alone, `F(...)` or `(F(...))`, F not
    // one of its parameters; empty otherwise.
    static std::string cCalledByBody(const std::string& body, const std::vector<std::string>& params)
    {
      std::string_view b = body;
      auto trim = [&]()
      {
        while (!b.empty() && isspace((unsigned char)b.front()))
          b.remove_prefix(1);
        while (!b.empty() && isspace((unsigned char)b.back()))
          b.remove_suffix(1);
      };
      // (the `)` closing the `(` at `open`, string and character literals skipped; npos without one)
      auto closing = [&](size_t open)
      {
        int depth = 0;
        for (size_t k = open; k < b.size(); ++k)
        {
          char c = b[k];
          if (size_t end = commentEnd(b, k); end != std::string_view::npos)
          {
            k = end - 1; // (a comment: no parentheses, no literals)
            continue;
          }
          if (c == '"' || c == '\'')
          {
            for (++k; k < b.size() && b[k] != c; ++k)
              if (b[k] == '\\')
                ++k;
            continue;
          }
          if (c == '(')
            ++depth;
          else if (c == ')' && --depth == 0)
            return k;
        }
        return std::string_view::npos;
      };
      trim();
      while (b.size() >= 2 && b.front() == '(' && closing(0) == b.size() - 1)
      {
        b = b.substr(1, b.size() - 2);
        trim();
      }
      size_t e = 0;
      while (e < b.size() && isIdentChar(b[e]))
        ++e;
      size_t open = e;
      while (open < b.size() && isspace((unsigned char)b[open]))
        ++open;
      if (e == 0 || isdigit((unsigned char)b[0]) || open >= b.size() || b[open] != '(' || closing(open) != b.size() - 1)
        return "";
      std::string name(b.substr(0, e));
      return std::find(params.begin(), params.end(), name) == params.end() ? name : "";
    }
    // The type a call of `called` at offset returns where the code's call names no declaration of its file: through a
    // function-like macro whose body is a call (curl's `#define memrchr(x,y,z) Curl_memrchr((x),(y),(z))`; OpenSSL's
    // OPENSSL_malloc, a system header's macro written out, calls CRYPTO_malloc), of the library's function or variable
    // of a function pointer type (curl's malloc is its Curl_cmalloc), of one that a macro's expansion declares at file
    // scope (cMacroDeclared: SDL's X11_XrmGetResource), or of a system function as kpp's C import declares it
    // (cSystemDeclarations: OpenSSL's X509_get_ext_d2i returns a void*). Null where unknown, and where the library's
    // declarations of the name return types of two spellings (two files' static functions).
    Type* cCalleeResult(const std::string& called, uint32_t offset, int depth = 0) const
    {
      if (depth > 8)
        return nullptr;
      if (const LocalMacro* macro = localMacroAt(called, offset))
      {
        std::string inner = cCalledByBody(macro->body, macro->params);
        return inner.empty() ? nullptr : cCalleeResult(inner, offset, depth + 1);
      }
      if (cLibraryCallees)
        if (auto found = cLibraryCallees->find(called); found != cLibraryCallees->end())
        {
          Type* result = nullptr;
          for (Decl* d : found->second)
          {
            Type* t = cResultOfDecl(d);
            if (!t || (result && cSpelling(result) != cSpelling(t)))
              return nullptr;
            result = t;
          }
          return result;
        }
      if (Decl* declared = cMacroDeclared(called)) // (of a macro's expansion at file scope: SDL_x11dyn.h's SDL_X11_SYM)
        return cResultOfDecl(declared);
      if (cSystemDeclarations)
        if (auto found = cSystemDeclarations->find(called); found != cSystemDeclarations->end())
          return found->second->returnType;
      return nullptr;
    }
    // The name a call of `written` at offset calls where written is an object-like macro that names a function, a
    // header's (headerAliases: ogg's `#define _ogg_malloc malloc`, OpenSSL's bio_local.h `#define UP_fclose fclose`) or the
    // file's own (OpenSSL's legacy_blake2.c `#define blake2s_update ossl_blake2s_update`): what the conversion writes
    // there, and the parse, which reads the name, does not know. written itself where it is no such macro.
    std::string cAliasedCallee(const std::string& written, uint32_t offset)
    {
      std::string called = written;
      if (headerAliases)
        if (auto alias = headerAliases->find(called); alias != headerAliases->end())
          called = alias->second;
      // (a C header's object-like macros are objectMacros, the file's own cOwnObjectAt's: cMacroTextAt; a name only)
      if (std::optional<std::string> text = cMacroTextAt(called, offset))
      {
        size_t a = text->find_first_not_of(" \t\r\n"), b = text->find_last_not_of(" \t\r\n");
        std::string name = a == std::string::npos ? std::string() : text->substr(a, b - a + 1);
        if (!name.empty() && !isdigit((unsigned char)name[0]) && std::all_of(name.begin(), name.end(), [](char c) { return isIdentChar(c); }))
          called = name;
      }
      return called;
    }
    // The library's function of a name, as cLibraryCallees has its declarations, where they all declare one function
    // of the same parameters: what a call of it through a macro converts its arguments to. Null where there is none, a
    // variable of a function pointer type is one, or two files' static functions of the name take different parameters.
    FunctionDecl* cLibraryFunction(const std::string& name) const
    {
      if (!cLibraryCallees)
        return nullptr;
      auto found = cLibraryCallees->find(name);
      if (found == cLibraryCallees->end())
        return nullptr;
      FunctionDecl* first = nullptr;
      for (Decl* d : found->second)
      {
        if (d->kind != NodeKind::FunctionDecl)
          return nullptr;
        auto* f = static_cast<FunctionDecl*>(d);
        if (first)
        {
          if (f->params.size() != first->params.size())
            return nullptr;
          for (size_t a = 0; a < f->params.size(); ++a)
          {
            if (f->params[a]->kind != NodeKind::ParamDecl || first->params[a]->kind != NodeKind::ParamDecl)
              return nullptr;
            if (cSpelling(static_cast<ParamDecl*>(f->params[a])->type) != cSpelling(static_cast<ParamDecl*>(first->params[a])->type))
              return nullptr;
          }
        }
        else
          first = f;
      }
      return first;
    }
    // The type of a C expression, as far as the conversions below need it: null when unknown.
    Type* cTypeOf(Expr* e)
    {
      static BuiltinType voidType = []
      {
        BuiltinType v;
        v.kind = NodeKind::BuiltinType;
        v.token = 0;
        v.keyword = Kw::void_;
        return v;
      }();
      static PointerType voidPointer = []
      {
        PointerType p;
        p.kind = NodeKind::PointerType;
        p.token = 0;
        p.pointee = &voidType;
        return p;
      }();
      if (!e)
        return nullptr;
      switch (e->kind)
      {
        case NodeKind::ParenExpr: return cTypeOf(static_cast<ParenExpr*>(e)->inner);
        case NodeKind::NameExpr:
        {
          auto* name = static_cast<NameExpr*>(e);
          if ((name->resolved && !cDeclaresType(name->resolved)) || name->name.global || name->name.parts.size() != 1 ||
              name->name.parts[0].symbol == UINT32_MAX || e->token >= toks.size())
            return cDeclType(name->resolved);
          // (a macro constant, which the parse reads as a name it does not know, or as another file's type of its name,
          // cDeclaresType: its expansion's cast, the function-like macros its text calls expanded too, eglplatform.h's
          // EGL_CAST; else a variable of a macro's expansion at file scope, cMacroDeclared: SDL_x11dyn.h's SDL_X11_SYM,
          // `extern SDL_DYNX11FN_##fn X11_##fn;`)
          uint32_t offset = toks[e->token].offset;
          std::string spelled(symbols.name(name->name.parts[0].symbol));
          if (std::optional<std::string> text = cMacroTextAt(spelled, offset))
            return cMacroCastType(preExpandedSpelling(*text, offset));
          return cDeclType(cMacroDeclared(spelled));
        }
        case NodeKind::MemberExpr:
        {
          auto* m = static_cast<MemberExpr*>(e);
          // (a member of this file's own struct, where the parse took another file's of the tag: cOwnStructFor)
          Type* base = nullptr;
          bool baseRead = false, ofOwnStruct = false;
          if (m->resolved && m->member.parts.size() == 1 && in.c)
          {
            base = cTypeOf(m->base);
            baseRead = true;
            if (Decl* own = cMemberOf(base, m->member.parts[0].symbol, m->op == P::Arrow, &ofOwnStruct); own && ofOwnStruct)
              return cDeclType(own);
          }
          if (Type* t = cDeclType(m->resolved))
            return t;
          if (m->member.parts.size() != 1)
            return nullptr;
          return cDeclType(cMemberOf(baseRead ? base : cTypeOf(m->base), m->member.parts[0].symbol, m->op == P::Arrow));
        }
        case NodeKind::CallExpr:
        {
          Expr* callee = cCalled(static_cast<CallExpr*>(e)->callee);
          if (FunctionDecl* own = cOwnFunctionDeclaredByType(callee))
            return own->returnType;
          if (FunctionDecl* named = cFunctionOfMacroUse(callee)) // (`OPGEN(LAST)(ctx)`)
            return named->returnType;
          if (callee->kind != NodeKind::NameExpr || !static_cast<NameExpr*>(callee)->resolved ||
              static_cast<NameExpr*>(callee)->resolved->kind != NodeKind::FunctionDecl)
          {
            // through a function pointer (minizip's `bufio->filefunc.zopendisk_file(...)`)
            Type* f = cBare(cTypeOf(callee));
            if (f && f->kind == NodeKind::PointerType)
              f = cBare(static_cast<PointerType*>(f)->pointee);
            if (f && f->kind == NodeKind::FunctionType)
              return static_cast<FunctionType*>(f)->result;
          }
          if (callee->kind != NodeKind::NameExpr)
            return nullptr;
          auto* name = static_cast<NameExpr*>(callee);
          if (name->resolved && name->resolved->kind == NodeKind::FunctionDecl)
            return cOwnFunctionFor(static_cast<FunctionDecl*>(name->resolved))->returnType;
          if (!name->resolved && name->name.parts.size() == 1 && name->name.parts[0].symbol != UINT32_MAX && callee->token < toks.size())
          {
            // (a header's macro that names the function: ogg's `#define _ogg_malloc malloc`, or the file's own)
            std::string written(symbols.name(name->name.parts[0].symbol));
            uint32_t offset = toks[callee->token].offset;
            if (Type* result = cCalleeResult(written, offset))
              return result;
            if (const LocalMacro* macro = localMacroAt(written, offset))
              if (Type* member = cMacroMemberType(*macro, static_cast<CallExpr*>(e)))
                return member;
            std::string called = cAliasedCallee(written, offset);
            if (called != written)
              if (Type* result = cCalleeResult(called, offset))
                return result;
            if (FunctionDecl* own = called == written ? cOwnFunction(written) : nullptr)
              return own->returnType;
            if (cReturnsVoidPointer(called))
              return &voidPointer;
          }
          return nullptr;
        }
        case NodeKind::CastExpr: return static_cast<CastExpr*>(e)->type;
        case NodeKind::FunctionalCastExpr: return static_cast<FunctionalCastExpr*>(e)->type; // (a compound literal)
        case NodeKind::IndexExpr:
        {
          Type* t = cBare(cTypeOf(static_cast<IndexExpr*>(e)->base));
          return !t ? nullptr : t->kind == NodeKind::PointerType ? static_cast<PointerType*>(t)->pointee : t->kind == NodeKind::ArrayType ? static_cast<ArrayType*>(t)->element : nullptr;
        }
        case NodeKind::UnaryExpr:
        {
          auto* u = static_cast<UnaryExpr*>(e);
          if (!u->isKeyword && u->op == uint32_t(P::Star) && !u->postfix)
          {
            Type* t = cBare(cTypeOf(u->operand));
            return t && t->kind == NodeKind::PointerType ? static_cast<PointerType*>(t)->pointee : nullptr;
          }
          // (an address, `&x`: a pointer to x's type, OpenSSL's property_test.c `ossl_method_store_add(store, &prov,
          // ...)` of its own `OSSL_PROVIDER prov`)
          if (!u->isKeyword && u->op == uint32_t(P::Amp) && !u->postfix)
            if (Type* t = cTypeOf(u->operand))
            {
              PointerType& pointer = cAddressTypes.emplace_back();
              pointer.kind = NodeKind::PointerType;
              pointer.token = t->token;
              pointer.pointee = t;
              return &pointer;
            }
          return nullptr;
        }
        case NodeKind::BinaryExpr:
        {
          auto* b = static_cast<BinaryExpr*>(e);
          if (!b->isKeyword && (b->op == uint32_t(P::Assign) || b->op == uint32_t(P::PlusAssign) || b->op == uint32_t(P::MinusAssign)))
            return cTypeOf(b->lhs);
          if (!b->isKeyword && (b->op == uint32_t(P::Plus) || b->op == uint32_t(P::Minus)))
          {
            // pointer arithmetic keeps the pointer's type (a pointer minus a pointer is no pointer)
            Type* l = cTypeOf(b->lhs);
            Type* bare = cBare(l);
            if (bare && bare->kind == NodeKind::PointerType)
            {
              Type* r = cBare(cTypeOf(b->rhs));
              return r && r->kind == NodeKind::PointerType ? nullptr : l;
            }
          }
          return nullptr;
        }
        case NodeKind::ConditionalExpr:
        {
          // (a null pointer constant beside a pointer has the pointer's type, C11 6.5.15: libbacktrace's dwarf_lookup_pc
          // assigns `cond ? NULL : bsearch (...)`, a void*, to its `struct unit_addrs *entry`, NULL the game's 0L)
          auto* c = static_cast<ConditionalExpr*>(e);
          if (c->then && cNullPointerConstant(c->then))
          {
            Type* other = cTypeOf(c->else_);
            Type* bare = cBare(other);
            if (bare && bare->kind == NodeKind::PointerType)
              return other;
          }
          return cTypeOf(c->then ? c->then : c->cond);
        }
        default: return nullptr;
      }
    }
    // Whether a C expression is a null pointer constant (C11 6.3.2.3): an integer 0, in parentheses or not, NULL (C11
    // 7.19: one by definition; the game's C libraries' build defines it as 0L), or a macro's name whose body is an
    // integer 0 or C's cast of 0 to void*.
    bool cNullPointerConstant(Expr* e)
    {
      while (e && e->kind == NodeKind::ParenExpr)
        e = static_cast<ParenExpr*>(e)->inner;
      if (!e || e->token >= toks.size())
        return false;
      if (e->kind == NodeKind::LiteralExpr)
        return static_cast<LiteralExpr*>(e)->literalKind == TokenKind::Number && isZeroLiteral(spelling(e->token));
      if (e->kind != NodeKind::NameExpr)
        return false;
      auto* name = static_cast<NameExpr*>(e);
      if (name->resolved || name->name.global || name->name.parts.size() != 1 || name->name.parts[0].symbol == UINT32_MAX)
        return false;
      std::string spelled(symbols.name(name->name.parts[0].symbol));
      if (spelled == "NULL")
        return true;
      if (!preprocessed)
        return false;
      auto macro = preprocessed->defined.find(spelled);
      if (macro == preprocessed->defined.end())
        return false;
      std::string body; // (0, 0L, (0): zeros and a suffix, in parentheses or not)
      for (char c : macro->second)
        if (c != ' ' && c != '\t' && c != '(' && c != ')')
          body += c;
      return isZeroLiteral(body) || cNullPointerCast(macro->second);
    }
    // The type of a call of a function-like macro whose body is a member of one of its arguments, through `->` and `.`
    // (libpng's `#define png_control_jmp_buf(pc) ((pc)->error_buf)`, its C build's): C types the use by its expansion,
    // which the parse does not read (it reads a call of a function it does not know), and converts the void* member
    // where longjmp takes a jmp_buf, kpp with a cast. Null where the body is no such path.
    Type* cMacroMemberType(const LocalMacro& macro, CallExpr* call)
    {
      // the body's tokens, roughly: names and numbers, `->`, the other characters one each
      std::vector<std::string> t;
      const std::string& b = macro.body;
      for (size_t i = 0; i < b.size();)
      {
        if (isspace((unsigned char)b[i]))
        {
          ++i;
          continue;
        }
        size_t end = i + 1;
        if (isIdentChar(b[i]))
          while (end < b.size() && isIdentChar(b[end]))
            ++end;
        else if (b.compare(i, 2, "->") == 0)
          end = i + 2;
        t.push_back(b.substr(i, end - i));
        i = end;
      }
      size_t begin = 0, end = t.size();
      auto closing = [&](size_t open)
      {
        int depth = 0;
        for (size_t k = open; k < end; ++k)
          if ((depth += t[k] == "(" ? 1 : t[k] == ")" ? -1 : 0) == 0)
            return k;
        return std::string::npos;
      };
      while (end - begin >= 2 && t[begin] == "(" && closing(begin) == end - 1)
        ++begin, --end;
      // the argument, a parameter's name in parentheses or not, then `->` or `.` and a member's name, as often as written
      size_t at = begin;
      std::string param;
      if (at + 2 < end && t[at] == "(" && t[at + 2] == ")")
        param = t[at + 1], at += 3;
      else if (at < end)
        param = t[at++];
      auto p = std::find(macro.params.begin(), macro.params.end(), param);
      if (p == macro.params.end() || macro.params.size() != call->args.size() || at == end)
        return nullptr;
      Type* type = cTypeOf(call->args[size_t(p - macro.params.begin())]);
      for (; type && at < end; at += 2)
      {
        if (at + 1 >= end || (t[at] != "->" && t[at] != ".") || !isIdentChar(t[at + 1][0]) ||
            isdigit((unsigned char)t[at + 1][0]))
          return nullptr;
        type = cDeclType(cMemberSpelled(type, t[at + 1], t[at] == "->"));
      }
      return type;
    }
    // Where an expression ends, from its first token: after its last token, before the `;`, `,` or closing bracket
    // that ends the initializer, assignment, argument or return value it is, and before the blanks and comments ahead
    // of it (a cast's `)` after the last value of braces, `(uint32_t)(-1) }`, not `(uint32_t)(-1 )}`).
    uint32_t cExpressionEnd(uint32_t first) const
    {
      int depth = 0;
      for (uint32_t i = first; i < toks.size(); ++i)
      {
        const Token& t = toks[i];
        bool ends = false;
        if (t.is(P::LParen) || t.is(P::LBracket) || t.is(P::LBrace))
          ++depth;
        else if (t.is(P::RParen) || t.is(P::RBracket) || t.is(P::RBrace))
          ends = depth-- == 0;
        else if (depth == 0 && (t.is(P::Semi) || t.is(P::Comma)))
          ends = true;
        if (ends)
          return i > first ? endOffset(i - 1) : t.offset;
      }
      return uint32_t(text.size());
    }
    static uint32_t cFirstToken(Expr* e)
    {
      for (;;)
      {
        if (e->kind == NodeKind::MemberExpr)
          e = static_cast<MemberExpr*>(e)->base;
        else if (e->kind == NodeKind::CallExpr)
          e = static_cast<CallExpr*>(e)->callee;
        else if (e->kind == NodeKind::IndexExpr)
          e = static_cast<IndexExpr*>(e)->base;
        else if (e->kind == NodeKind::UnaryExpr && static_cast<UnaryExpr*>(e)->postfix)
          e = static_cast<UnaryExpr*>(e)->operand;
        else if (e->kind == NodeKind::BinaryExpr)
          e = static_cast<BinaryExpr*>(e)->lhs;
        else if (e->kind == NodeKind::ConditionalExpr)
          e = static_cast<ConditionalExpr*>(e)->cond;
        else
          return e->token;
      }
    }
    // An insertion before the token at offset, which a rewrite of that token (a header's name macro
    // written out: `_ogg_malloc` as `malloc`) would cancel: then it goes into the rewrite's text.
    void cInsertBefore(uint32_t offset, const std::string& s)
    {
      for (Edit& e : edits)
        if (e.offset == offset && e.length > 0)
        {
          e.text = s + e.text;
          return;
        }
      insert(offset, s);
    }
    // An insertion before the token at offset that encloses what earlier ones put there (a cast of an expression that
    // starts with a cast inserted already, cWalkExpr's operands coming first): before them, or into a rewrite of the
    // token as cInsertBefore puts it.
    void cInsertOuter(uint32_t offset, const std::string& s)
    {
      for (Edit& e : edits)
        if (e.offset == offset && e.length > 0)
        {
          e.text = s + e.text;
          return;
        }
      auto at = std::find_if(edits.begin(), edits.end(), [&](const Edit& e) { return e.offset == offset && e.length == 0; });
      edits.insert(at, Edit{offset, 0, s});
    }
    // A closing after the token that ends before offset, which a rewrite of the token at offset would cancel: then it goes
    // first into the rewrite's text.
    void cInsertClosing(uint32_t offset, const std::string& s)
    {
      for (Edit& e : edits)
        if (e.offset == offset && e.length > 0)
        {
          e.text = s + e.text;
          return;
        }
      insert(offset, s);
    }
    // C: a top-level declaration of a name its file keeps to itself (cPrivate): `private` before the
    // whole declaration and its `static` gone, also a `static` a keyword macro writes (zstd's
    // FORCE_INLINE_TEMPLATE, `static inline`), which drops the word from that rewrite.
    std::string cDeclName(Decl* d) const
    {
      const QualifiedName* name = d->kind == NodeKind::FunctionDecl ? &static_cast<FunctionDecl*>(d)->name
                                : d->kind == NodeKind::VariableDecl ? &static_cast<VariableDecl*>(d)->name
                                : d->kind == NodeKind::ClassDecl    ? &static_cast<ClassDecl*>(d)->name
                                : d->kind == NodeKind::EnumDecl     ? &static_cast<EnumDecl*>(d)->name
                                                                    : nullptr;
      if (!name || name->empty() || name->last().symbol == UINT32_MAX)
        return {};
      return std::string(symbols.name(name->last().symbol));
    }
    // C: a tag's name as the conversion writes it, renamed (cRenameTags) when another name of the library is it too: the
    // name its file's private ones hold (cPrivate), where the variable or function of the tag's name is another.
    static std::string cWrittenTag(const Decl* d, const std::string& name, const std::set<std::string>* renamed)
    {
      if (name.empty() || !renamed || !renamed->count(name) || (d->kind != NodeKind::ClassDecl && d->kind != NodeKind::EnumDecl))
        return name;
      Kw keyword = d->kind == NodeKind::EnumDecl ? Kw::enum_ : static_cast<const ClassDecl*>(d)->keyword;
      return name + (keyword == Kw::enum_ ? "_enum" : keyword == Kw::union_ ? "_union" : "_struct");
    }
    void cMakePrivate(Decl* d)
    {
      std::string name = cWrittenTag(d, cDeclName(d), cRenamedTags);
      bool anonymousEnum = d->kind == NodeKind::EnumDecl && name.empty();
      if (!cPrivate || (name.empty() && !anonymousEnum) || !(anonymousEnum ? cPrivate->count("") : cPrivate->count(name)))
        return;
      writePrivate(d);
    }
    // Whether a namespace and each in it has a name and is not inline.
    static bool namedNamespacesOnly(const NamespaceDecl* n)
    {
      return (n->name != UINT32_MAX || !n->nested.empty()) && !n->isInline && std::all_of(n->decls.begin(), n->decls.end(), [](Decl* d) {
        return d->kind != NodeKind::NamespaceDecl || namedNamespacesOnly(static_cast<NamespaceDecl*>(d));
      });
    }
    // Whether the conversion takes a using-directive out: a source file's, the names it finds written qualified
    // (collectDirectiveRanges), or std's (kpp has none).
    bool directiveGoes(const Decl* d) const
    {
      if (nameText(static_cast<const UsingDirectiveDecl*>(d)->name, symbols) == "std")
        return true;
      return d->token < toks.size() && std::any_of(directiveRanges.begin(), directiveRanges.end(), [&](const DirectiveRange& r)
                                                   { return r.removed && r.begin == toks[d->token].offset; });
    }
    // The tokens of the `{` and after the `}` of an anonymous namespace whose braces cUnwrapAnonymousNamespace takes,
    // UINT32_MAX for one it leaves.
    std::pair<uint32_t, uint32_t> anonymousNamespaceToUnwrap(const NamespaceDecl* n) const
    {
      constexpr std::pair<uint32_t, uint32_t> none = {UINT32_MAX, UINT32_MAX};
      for (const Decl* inner : n->decls)
        if ((inner->kind == NodeKind::UsingDirectiveDecl && !directiveGoes(inner) && !libraryDirectives.count(inner->token)) ||
            (inner->kind == NodeKind::NamespaceDecl && !namedNamespacesOnly(static_cast<const NamespaceDecl*>(inner))))
          return none;
      uint32_t open = n->token;
      while (open < toks.size() && !toks[open].is(P::LBrace))
        ++open;
      uint32_t close = n->endToken;
      while (close > open && !toks[close - 1].is(P::RBrace))
        --close;
      if (n->isInline || open >= toks.size() || close <= open + 1 || !toks[n->token].is(Kw::namespace_))
        return none;
      return {open, close};
    }
    // C++: whether a declaration written at offset may be `private`, a source file's own (design.md 15): it stands at the
    // file's top level or directly in the blocks of named namespaces, or of anonymous ones whose braces go.
    bool privateStandsAt(uint32_t offset) const
    {
      int blocks = 0;
      Span<Decl*> decls = in.parsed->decls;
      for (bool inside = true; inside;)
      {
        inside = false;
        for (const Decl* d : decls)
          if (d->kind == NodeKind::NamespaceDecl && d->endToken > d->token && d->endToken <= toks.size() && toks[d->token].offset < offset &&
              offset < endOffset(d->endToken - 1))
          {
            auto* n = static_cast<const NamespaceDecl*>(d);
            if (n->name == UINT32_MAX && n->nested.empty() && anonymousNamespaceToUnwrap(n).first == UINT32_MAX)
              return false;
            ++blocks;
            decls = n->decls;
            inside = true;
            break;
          }
      }
      return braceDepthAt(offset) == blocks;
    }
    // C++: an anonymous namespace at a source file's global scope (Atlas.cpp's helpers, AppManager.cpp's
    // ConfirmationBoxConnectToServer) or a named namespace's: its braces go and its declarations are the file's private
    // ones (design.md 15), those of the named namespaces in it too, when it holds no unnamed or inline namespace and no
    // using-directive that stays, unless it is private (which is for a file's top level and its named namespaces' blocks). Until 2026-12-22
    // one with a using-directive that went kept its braces, its names the program's (keyframes_general.cc's `namespace {
    // using namespace blender::animrig; ...`), and at the file's top level its declarations had `private`, a parse error.
    bool cUnwrapAnonymousNamespace(NamespaceDecl* n)
    {
      auto [open, close] = anonymousNamespaceToUnwrap(n);
      if (open == UINT32_MAX)
        return false;
      uint32_t end = endOffset(open);
      remove(toks[n->token].offset, end - toks[n->token].offset);
      remove(toks[close - 1].offset, toks[close - 1].length);
      counts.add("C++ anonymous namespaces unwrapped, their declarations private");
      return true;
    }
    // The place of a function defined out of its namespace's block, `static int lib::pick(int value) {...}`: the tokens of its name
    // and of the qualifier before it, and the namespace as the block it is written in names it. No name for any other function; no
    // namespace where `namespace lib { private i32 pick(i32 value) {...} }` could be another function: its result names what the
    // namespace declares too, which C++ looks up around the definition, or the namespace is inline, or its name is written otherwise.
    struct OutOfItsBlock
    {
      uint32_t name = UINT32_MAX, qualifier = UINT32_MAX;
      std::string space;
    };
    OutOfItsBlock outOfItsNamespacesBlock(const FunctionDecl* f, uint32_t first) const
    {
      OutOfItsBlock out;
      if (in.c || !f->body || !f->parent || f->parent->kind != NodeKind::NamespaceDecl || f->name.parts.size() != 1 || f->name.last().special != 0)
        return out;
      uint32_t name = first, end = std::min<uint32_t>(f->body->token, uint32_t(toks.size()));
      while (name + 1 < end && !(toks[name].getKind() == TokenKind::Identifier && toks[name].id == f->name.last().symbol && toks[name + 1].is(P::LParen)))
        ++name;
      uint32_t qualifier = name;
      while (name + 1 < end && qualifier > first + 1 && toks[qualifier - 1].is(P::ColonColon) && toks[qualifier - 2].getKind() == TokenKind::Identifier)
        qualifier -= 2;
      if (qualifier == name)
        return out;
      out.name = name;
      out.qualifier = qualifier;
      std::string path, around = namespaceAround(toks[name].offset);
      for (const std::string& part : namespaceNamesAround(f, symbols))
        path += part + "::";
      bool same = !toks[qualifier - 1].is(P::ColonColon) && path.compare(0, 2, "::") != 0 && path.find("::::") == std::string::npos &&
                  path.size() > around.size() + 2 && path.compare(0, around.size(), around) == 0;
      for (const Decl* p = f->parent; p; p = p->parent)
        same = same && !(p->kind == NodeKind::NamespaceDecl && static_cast<const NamespaceDecl*>(p)->isInline);
      for (const Edit& e : edits)
        same = same && !(e.offset >= toks[qualifier].offset && e.offset < toks[name].offset);
      if (scopeNames)
        if (auto names = scopeNames->find(path); names != scopeNames->end())
          for (uint32_t k = first; k < qualifier; ++k)
            same = same && !(toks[k].getKind() == TokenKind::Identifier && !(k > 0 && toks[k - 1].is(P::ColonColon)) && names->second.count(std::string(spelling(k))));
      if (same)
        out.space = path.substr(around.size(), path.size() - around.size() - 2);
      return out;
    }
    // The end of the block that writePrivate wrote around such a function, and its namespace: the next one's goes on in it.
    uint32_t blockWrittenTo = UINT32_MAX;
    std::string blockWrittenFor;
    // `private` before a declaration (design.md 15) and its `static` gone, also a `static` a keyword
    // macro writes (zstd's FORCE_INLINE_TEMPLATE, `static inline`), which drops the word from that
    // rewrite. Not a function's prototype or a type's forward declaration: the conversion removes
    // those, kpp needs none.
    // scope, index: d's place among its scope's declarations, for one in an `extern "C" {` block, which closes before
    // it and opens again after it (privateInExternC), a run of private declarations taken together.
    bool braceBetween(const Decl* a, const Decl* b) const
    {
      for (uint32_t k = a->endToken; k < b->token && k < toks.size(); ++k)
        if (toks[k].is(P::LBrace) || toks[k].is(P::RBrace))
          return true;
      return false;
    }
    // C++: whether the words of an object-like macro written out at token k make a declaration static (`static`,
    // `static inline`): stb_truetype.h's STBTT_DEF under STBTT_STATIC, which imgui_draw.cpp defines. The parse saw
    // a name there, not the keyword, so the declaration has no DF_Static (staticByMacro).
    bool isStaticMacroAt(uint32_t k) const
    {
      if (in.c || k >= toks.size() || toks[k].getKind() != TokenKind::Identifier || objectMacros.empty())
        return false;
      auto macro = objectMacros.find(std::string(spelling(k)));
      if (macro == objectMacros.end() || !macroHoldsAt(macro->first, toks[k].offset))
        return false;
      const std::string& body = macro->second;
      for (size_t a = 0; a < body.size();)
      {
        size_t b = body.find_first_of(" \t", a);
        if (b == std::string::npos)
          b = body.size();
        if (body.compare(a, b - a, "static") == 0)
          return true;
        a = b + 1;
      }
      return false;
    }
    // C++: a declaration made static by such a macro among its words before its name (up to its parameters,
    // initializer or end, as writePrivate reads them; the declaration's token is its first word, the macro).
    bool staticByMacro(Decl* d) const
    {
      if (in.c || objectMacros.empty())
        return false;
      uint32_t start = declStart(d), k = d->token;
      while (k > 0 && toks[k - 1].offset >= start)
        --k;
      for (; k < toks.size() && !toks[k].is(P::LParen) && !toks[k].is(P::Assign) && !toks[k].is(P::LBrace) && !toks[k].is(P::Semi); ++k)
        if (isStaticMacroAt(k))
          return true;
      return false;
    }
    // C++: whether an offset is inside an `extern "C" { ... }` block of the file. A function declared in one has C
    // linkage, and so has a later declaration of it outside it (the resolver's externCRedeclarations), which is
    // not in the block: stb_truetype's definitions after the block of their prototypes.
    bool insideExternCBlock(uint32_t offset)
    {
      if (!externCBlocksFound)
      {
        externCBlocksFound = true;
        for (uint32_t k = 0; k + 2 < toks.size(); ++k)
          if (toks[k].is(Kw::extern_) && toks[k + 1].getKind() == TokenKind::String && spelling(k + 1) == "\"C\"" && toks[k + 2].is(P::LBrace))
          {
            uint32_t m = k + 2;
            for (int depth = 0; m < toks.size(); ++m)
              if (toks[m].is(P::LBrace))
                ++depth;
              else if (toks[m].is(P::RBrace) && --depth == 0)
                break;
            externCBlocks.push_back({toks[k].offset, m < toks.size() ? toks[m].offset : uint32_t(text.size())});
          }
      }
      for (const auto& [begin, end] : externCBlocks)
        if (begin <= offset && offset < end)
          return true;
      return false;
    }
    // (prototype: d is a function's declaration without a body that the conversion keeps)
    void writePrivate(Decl* d, const Span<Decl*>* scope = nullptr, size_t index = 0, bool prototype = false)
    {
      uint32_t start = 0;
      if (!privateOrSharedStart(d, start, prototype))
        return;
      // A specialization and a definition out of its class's block declare no name of their file (design.md 15): the
      // first is its template's, private where its template is, the second what its declaration in the class says
      // (`private class Foo` and its `i32 Foo::count = 0;`, `struct Foo::Inner {...}`). Until 2026-12-20 each was written
      // private, as abseil's charconv.cc's anonymous namespace's `template <> struct FloatTraits<double>` and its
      // numbers.cc's and gflags.cc's static members of an anonymous namespace's class, which kpp refuses.
      const QualifiedName* name = d->kind == NodeKind::FunctionDecl   ? &static_cast<FunctionDecl*>(d)->name
                                  : d->kind == NodeKind::VariableDecl ? &static_cast<VariableDecl*>(d)->name
                                  : d->kind == NodeKind::ClassDecl    ? &static_cast<ClassDecl*>(d)->name
                                                                      : nullptr;
      bool specialization = (d->flags & DF_Specialization) || (name && !name->empty() && name->last().hasTemplateArgs &&
                                                               d->kind != NodeKind::ClassDecl);
      bool qualified = name && name->parts.size() > 1;
      // (a class's name as the C++ parse keeps it is its last part: `struct Foo::Inner {` read from its tokens)
      if (d->kind == NodeKind::ClassDecl)
        for (uint32_t k = declFirstToken(d); k + 1 < toks.size() && !toks[k].is(P::LBrace) && !toks[k].is(P::Semi) &&
                                             !toks[k].is(P::Colon);
             ++k)
          qualified = qualified || (toks[k].getKind() == TokenKind::Identifier && toks[k + 1].is(P::ColonColon) &&
                                    k > 0 && (toks[k - 1].is(Kw::struct_) || toks[k - 1].is(Kw::class_) || toks[k - 1].is(Kw::union_)));
      if (specialization || qualified)
      {
        cPrivateAt.erase(start); // (no `private` at it: the writers of a definition moved or rewritten read cPrivateAt)
        dropStatic(d, start);
        counts.add(specialization ? "C++ specializations of a file's own template left its template's, not private"
                                  : "C++ definitions out of their class's block left their declaration's, not private");
        return;
      }
      uint32_t first = dropStatic(d, start);
      std::string before;
      // (a function defined out of its namespace's block, where the word cannot stand: in a block of its own, or in the one
      // written for the function before it)
      if (d->kind == NodeKind::FunctionDecl)
        if (OutOfItsBlock out = outOfItsNamespacesBlock(static_cast<FunctionDecl*>(d), first); out.name != UINT32_MAX)
        {
          if (out.space.empty())
          {
            cPrivateAt.erase(start);
            counts.add("C++ functions of a file defined out of their namespace's block left the program's: their result or namespace is not "
                       "written the same in the block");
            return;
          }
          remove(toks[out.qualifier].offset, toks[out.name].offset - toks[out.qualifier].offset);
          auto closing = std::find_if(edits.begin(), edits.end(), [&](const Edit& e) { return e.offset == blockWrittenTo && e.length == 0 && e.text == "\n}"; });
          bool goesOn = closing != edits.end() && blockWrittenFor == out.space &&
                        std::all_of(text.begin() + blockWrittenTo, text.begin() + std::min(start, uint32_t(text.size())), [](char c) { return isspace((unsigned char)c) || c == ';'; });
          if (goesOn)
            edits.erase(closing);
          else
            before = "namespace " + out.space + "\n{\n";
          blockWrittenTo = endOffset(d->endToken - 1);
          blockWrittenFor = out.space;
          insert(blockWrittenTo, "\n}");
          counts.add("C++ functions of a file defined out of their namespace's block written private in it");
        }
      // (a function defined `extern "C"` in an anonymous namespace, OpenEXR's `extern "C" void catchSigFpe (int sig,
      // siginfo_t* info, ucontext_t* ucon) {...}`, which its file gives sigaction: its name is its file's alone
      // ([basic.link] 4), and a private declaration is no extern "C" one. The words go, as a `static` does)
      if (!in.c && d->kind == NodeKind::FunctionDecl && (d->flags & DF_ExternC) && first + 2 < toks.size() &&
          toks[first].is(Kw::extern_) && toks[first + 1].getKind() == TokenKind::String && !toks[first + 2].is(P::LBrace))
      {
        remove(toks[first].offset, toks[first + 2].offset - toks[first].offset);
        counts.add("extern \"C\" of functions kept to their file removed");
      }
      if (scope && !in.c && (d->flags & DF_ExternC) && insideExternCBlock(start))
      {
        privateInExternC.insert(d);
        if (!(index > 0 && privateInExternC.count((*scope)[index - 1]) && !braceBetween((*scope)[index - 1], d)))
        {
          // (the block's first declaration: its `extern "C" {` goes instead, which would hold nothing)
          if (first >= 3 && toks[first - 1].is(P::LBrace) && toks[first - 2].getKind() == TokenKind::String && toks[first - 3].is(Kw::extern_))
            removeWholeLine(toks[first - 3].offset, endOffset(first - 1));
          else
            before = "}\n\n";
          counts.add("extern \"C\" blocks closed around private declarations");
        }
      }
      // (before the namespace that the token pass qualified the declaration's first name with, a removed using-directive's:
      // OpenEXR's `V3f ywFromHeader (const Header& header) {...}` in an anonymous namespace, `private Imath::V3f`; until
      // 2026-12-20 `Imath::private V3f`)
      uint32_t length = first < toks.size() && toks[first].offset == start ? uint32_t(toks[first].length) : 0;
      bool namespaceFirst = false, rewritten = false;
      for (const Edit& e : edits)
        if (e.offset == start)
        {
          namespaceFirst = namespaceFirst || (e.length == 0 && e.text.ends_with("::"));
          rewritten = rewritten || e.length > length;
        }
      if (namespaceFirst && !rewritten)
        insertFirst(start, length, before + "private ");
      // (before the use of a function-like macro that writes the declaration's template header or attributes, whose
      // expansion takes the place of what is inserted at it)
      else if (!in.c && macroUseBeginsDeclaration(start, first))
        cBeforeMacroUse[start] += before + "private ";
      else
        cInsertBefore(start, before + "private ");
      counts.add(in.c ? "C names kept to their file written private" : "C++ names kept to their file written private");
    }
    // C++: whether a function-like macro's use at start, whose first token is first, writes the beginning of a declaration
    // whose type or name follows it. Not one that writes the name too, `DEFINE(total) {...}` or GoogleTest's `TEST(Suite,
    // Name) {...}`: whether another file names what it writes is not known, and a test is never private.
    bool macroUseBeginsDeclaration(uint32_t start, uint32_t first) const
    {
      const LocalMacroUse* use = macroUseAt(start);
      uint32_t after = first;
      while (use && after < toks.size() && toks[after].offset < use->end)
        ++after;
      return use && after + 1 < toks.size() &&
             (toks[after].getKind() == TokenKind::Identifier || toks[after].getKind() == TokenKind::Keyword ||
              toks[after].is(P::ColonColon) || (toks[after].is(P::LBracket) && toks[after + 1].is(P::LBracket)));
    }
    // C++: a source file's own name that a header only it includes names (headerSharedNames), and a function of its own that a
    // header's template finds by an argument (foundByArgument), stays global, as the header's own names do: its `static` goes, as
    // writePrivate takes it, and no `private` comes.
    void writeShared(Decl* d)
    {
      uint32_t start = 0;
      if (!privateOrSharedStart(d, start))
        return;
      sharedAt.insert(start);
      dropStatic(d, start);
      counts.add(foundByArgument && foundByArgument->count(d) ? "C++ functions of a source file that a header's template finds by an argument kept global"
                                                              : "C++ names of a source file that a header only it includes names kept global");
    }
    // Where writePrivate or writeShared writes d (start: its first character), once; not a function's prototype (but one it
    // keeps, prototype) or a type's forward declaration, which the conversion removes.
    bool privateOrSharedStart(Decl* d, uint32_t& start, bool prototype = false)
    {
      if ((d->kind == NodeKind::FunctionDecl && !static_cast<FunctionDecl*>(d)->body && !prototype) ||
          (d->kind == NodeKind::ClassDecl && !static_cast<ClassDecl*>(d)->isDefinition) ||
          (d->kind == NodeKind::EnumDecl && !static_cast<EnumDecl*>(d)->isDefinition))
        return false;
      start = privateStart(d);
      return cPrivateAt.insert(start).second;
    }
    uint32_t privateStart(Decl* d)
    {
      uint32_t start = declStart(d);
      while (start < text.size() && (text[start] == ' ' || text[start] == '\t'))
        ++start;
      return start;
    }
    // A declaration's `static` gone, also one a keyword macro writes; the index of the declaration's first token.
    uint32_t dropStatic(Decl* d, uint32_t start)
    {
      uint32_t k = declFirstToken(d);
      while (k > 0 && toks[k - 1].offset >= start)
        --k;
      uint32_t first = k;
      for (; k < toks.size() && !toks[k].is(P::LParen) && !toks[k].is(P::Assign) && !toks[k].is(P::LBrace) && !toks[k].is(P::Semi); ++k)
        if ((spelling(k) == "__declspec" || spelling(k) == "__attribute__") && k + 1 < toks.size() && toks[k + 1].is(P::LParen))
        {
          // (`__declspec(noinline) static int f()`, `__attribute__((noinline)) static int f()`: the static after it)
          for (int depth = 0; ++k < toks.size();)
            if (toks[k].is(P::LParen))
              ++depth;
            else if (toks[k].is(P::RParen) && --depth == 0)
              break;
        }
        else if (toks[k].is(Kw::static_) || isStaticMacroAt(k))
        {
          // (a keyword macro's words, `static inline` -> `inline`, and in C++ a macro written out here that makes it
          // static, STBTT_DEF: the word goes from the text written for it, the macro's with the spaces after it when
          // it was all; trio's TRIO_PRIVATE, a keyword macro, keeps them: `private  void`)
          bool rewritten = false;
          for (Edit& e : edits)
            if (e.offset == toks[k].offset && e.length > 0)
            {
              std::string words;
              for (size_t a = 0; a < e.text.size();)
              {
                size_t b = e.text.find(' ', a);
                if (b == std::string::npos)
                  b = e.text.size();
                if (e.text.compare(a, b - a, "static") != 0)
                  words += (words.empty() ? "" : " ") + e.text.substr(a, b - a);
                a = b + 1;
              }
              e.text = words;
              if (words.empty() && !toks[k].is(Kw::static_) && e.length == toks[k].length)
              {
                uint32_t end = endOffset(k);
                while (end < text.size() && (text[end] == ' ' || text[end] == '\t'))
                  ++end;
                e.length = end - e.offset;
              }
              rewritten = true;
              break;
            }
          if (!rewritten && toks[k].is(Kw::static_))
          {
            uint32_t end = endOffset(k);
            while (end < text.size() && (text[end] == ' ' || text[end] == '\t'))
              ++end;
            remove(toks[k].offset, end - toks[k].offset);
          }
          break;
        }
      return first;
    }
    // A rewrite of the token at offset, which another rewrite of it (a keyword macro written out:
    // stb_image_write's `STBIWDEF` as `extern`) would cancel: then it takes that one's place.
    void cReplace(uint32_t offset, uint32_t length, const std::string& s)
    {
      for (Edit& e : edits)
        if (e.offset == offset && e.length == length)
        {
          e.text = s;
          return;
        }
      replace(offset, length, s);
    }
    // C: this file's own object-like macros, each with the text where it holds (from its #define to
    // its #undef or next #define: divsufsort.c defines STACK_SIZE twice), from the configured text
    // (the definitions of the branches the configuration keeps), and those that other files give it by place (givenMacros).
    struct COwnObject
    {
      std::string name, body;
      uint32_t from, to;
      bool given = false;
    };
    std::vector<COwnObject> cOwnObjects;
    bool cOwnObjectsRead = false;
    const std::string* cOwnObjectAt(const std::string& name, uint32_t offset)
    {
      if (!cOwnObjectsRead)
      {
        cOwnObjectsRead = true;
        std::string_view t = preprocessed ? std::string_view(preprocessed->configured) : text;
        std::map<std::string, size_t> open;
        auto close = [&](const std::string& name, size_t at)
        {
          if (auto o = open.find(name); o != open.end())
          {
            cOwnObjects[o->second].to = uint32_t(at);
            open.erase(o);
          }
        };
        size_t nextGiven = 0;
        auto takeGivenMacros = [&](size_t to)
        {
          for (; givenMacros && nextGiven < givenMacros->size() && (*givenMacros)[nextGiven].at <= to; ++nextGiven)
          {
            const GivenMacro& macro = (*givenMacros)[nextGiven];
            close(macro.name, macro.at);
            const size_t nameEnd = std::string_view("#define ").size() + macro.name.size();
            const size_t text = macro.line.find_first_not_of(' ', std::min(nameEnd, macro.line.size()));
            if (text == std::string::npos || macro.line[nameEnd] == '(')
              continue;
            open[macro.name] = cOwnObjects.size();
            cOwnObjects.push_back({macro.name, macro.line.substr(text), macro.at, UINT32_MAX, true});
          }
        };
        bool commentOpen = false;
        for (size_t at = 0; at < t.size();)
        {
          takeGivenMacros(at);
          size_t end = t.find('\n', at);
          if (end == std::string_view::npos)
            end = t.size();
          size_t lineStart = at;
          std::string line(t.substr(at, end - at));
          while (!line.empty() && (line.back() == '\\' || (line.back() == '\r' && line.size() > 1 && line[line.size() - 2] == '\\')) && end < t.size())
          {
            line.erase(line.find_last_of('\\'));
            size_t next = t.find('\n', end + 1);
            if (next == std::string_view::npos)
              next = t.size();
            line += " " + std::string(t.substr(end + 1, next - end - 1));
            end = next;
          }
          // (a block comment a directive's line opens goes on with it to the end of the line it closes on, as C reads
          // it, logicalLineEnd: `#define SUM 1 /* ...`, the comment closed on the next line before its `+ 2`)
          size_t first = line.find_first_not_of(" \t");
          if (!commentOpen && first != std::string::npos && line[first] == '#' && blockCommentOpenAfter(t.substr(lineStart, end - lineStart), false))
            if (size_t full = logicalLineEnd(t, lineStart, false); full > end)
            {
              line += continuationsAsSpaces(std::string(t.substr(end, full - end)));
              end = full;
            }
          commentOpen = blockCommentOpenAfter(t.substr(lineStart, end - lineStart), commentOpen);
          at = end + 1;
          size_t p = line.find_first_not_of(" \t");
          if (p == std::string::npos || line[p] != '#')
            continue;
          p = line.find_first_not_of(" \t", p + 1);
          if (p == std::string::npos)
            continue;
          bool define = line.compare(p, 6, "define") == 0, undef = line.compare(p, 5, "undef") == 0;
          if (!define && !undef)
            continue;
          p = line.find_first_not_of(" \t", p + (define ? 6 : 5));
          if (p == std::string::npos)
            continue;
          size_t n = p;
          while (n < line.size() && isIdentChar(line[n]))
            ++n;
          std::string name = line.substr(p, n - p);
          close(name, lineStart);
          if (!define || (n < line.size() && line[n] == '('))
            continue;
          // (a `//` or `/*` in a literal is the literal's: SDL's shader sources)
          std::string body = directiveWithoutComments(line.substr(n));
          size_t a = body.find_first_not_of(" \t\r"), b = body.find_last_not_of(" \t\r");
          body = a == std::string::npos ? std::string() : body.substr(a, b - a + 1);
          if (body.empty())
            continue;
          open[name] = cOwnObjects.size();
          cOwnObjects.push_back({name, body, uint32_t(end), UINT32_MAX});
        }
        takeGivenMacros(UINT32_MAX);
      }
      const std::string* found = nullptr;
      for (const COwnObject& o : cOwnObjects)
        if (o.name == name && o.from <= offset && offset < o.to)
          found = &o.body;
      return found;
    }
    // C: a written-out macro's body with the object macros it names written out too, as the
    // preprocessor rescans (inftrees.h's `#define ENOUGH (ENOUGH_LENS+ENOUGH_DISTS)`).
    std::string cExpandedObject(const std::string& body, uint32_t useOffset, int depth = 0)
    {
      if (depth > 16)
        return body;
      std::string out;
      for (size_t i = 0; i < body.size();)
      {
        if (size_t end = commentEnd(body, i); end != std::string::npos)
        {
          out.append(body, i, end - i); // (a comment as written: no macros, no literals)
          i = end;
          continue;
        }
        if (body[i] == '"' || body[i] == '\'')
        {
          size_t k = i + 1;
          while (k < body.size() && body[k] != body[i])
            k += body[k] == '\\' ? 2 : 1;
          out += body.substr(i, k + 1 - i);
          i = k + 1;
          continue;
        }
        if (isalpha((unsigned char)body[i]) || body[i] == '_')
        {
          size_t j = i;
          while (j < body.size() && isIdentChar(body[j]))
            ++j;
          std::string name = body.substr(i, j - i);
          auto macro = objectMacros.find(name);
          if (cOwnConstant(name))
            out += name;
          else if (const std::string* own = cOwnObjectAt(name, useOffset); own && *own != body && cWrittenOutMacros && cWrittenOutMacros->count("*"))
            out += cExpandedObject(*own, useOffset, depth + 1);
          else if (macro != objectMacros.end() && macro->second != body && macroHoldsAt(macro->first, useOffset))
            out += cExpandedObject(macro->second, useOffset, depth + 1);
          else if (cStaticRenames && cStaticRenames->count(name))
            out += cStaticRenames->at(name);
          else
            out += name;
          i = j;
          continue;
        }
        out += body[i++];
      }
      return out;
    }
    // C: an object-like macro a .c file defines once, at file scope, whose value is a number the
    // same at every use: a `private const auto` of its file (design.md 15) instead of its text
    // written out at its uses. Its body, with the header macros it names written out (as the
    // preprocessor rescans), is a literal, a negative one or parenthesized (so `x / SIZE` means
    // what it did), with no string (sizeof would differ) and no name but this file's other such
    // constants and type words (a variable it named would be the use's local in C, a global here).
    std::map<std::string, std::string> cOwnConstants; // name -> its value's text ("" once found not to be one)
    std::set<std::string> cScopeEnumerators; // an interface header's: its unscoped enumerations' enumerators
    // A declaration at the file's top level, from its first token to its last one's end
    struct CTopLevelRange
    {
      uint32_t from;
      uint32_t to;
      const Decl* declaration;
    };
    std::vector<CTopLevelRange> cTopLevelRanges;
    bool cTopLevelRangesRead = false;
    // The one an offset is in, nullptr outside them
    const CTopLevelRange* cTopLevelAround(uint32_t offset)
    {
      if (!cTopLevelRangesRead && in.parsed)
      {
        cTopLevelRangesRead = true;
        for (Decl* d : in.parsed->decls)
          if (d->endToken > d->token && d->endToken <= toks.size())
            cTopLevelRanges.push_back({toks[d->token].offset, endOffset(d->endToken - 1), d});
      }
      for (const CTopLevelRange& range : cTopLevelRanges)
        if (range.from <= offset && offset < range.to)
          return &range;
      return nullptr;
    }
    const std::string* cOwnConstant(const std::string& name, int depth = 0)
    {
      bool scope = isScopeHeader;
      if (!in.c || (in.path.extension() != ".c" && !scope) || !cWrittenOutMacros || !cWrittenOutMacros->count("*") || depth > 16)
        return nullptr;
      if (scope && cStandardName(name))
        return nullptr;
      if ((knownFunctionMacros.count(name) && !ownMacro(name)) || (macrosByPlace && macrosByPlace->count(name)))
        return nullptr;
      if (auto known = cOwnConstants.find(name); known != cOwnConstants.end())
        return known->second.empty() ? nullptr : &known->second;
      cOwnConstants[name] = std::string(); // (also while its body is checked: a cycle is no constant)
      cOwnObjectAt(std::string(), 0);
      const COwnObject* own = nullptr;
      for (const COwnObject& o : cOwnObjects)
        if (o.name == name)
        {
          if (own)
            return nullptr; // defined twice
          own = &o;
        }
      if (!own || own->to != UINT32_MAX)
        return nullptr;
      if (cTopLevelAround(own->from))
        return nullptr; // in a function or a struct
      // the body, header macros written out
      std::string value;
      std::string body = own->body;
      int expansions = 0;
      static const std::set<std::string> typeWords = {"sizeof", "unsigned", "signed", "int", "long", "short", "char", "float", "double", "void"};
      // (one that the file defines more than once, or undefines, has at each use of this one the text that holds there)
      auto definedOtherwise = [&](const std::string& word)
      {
        size_t definitions = 0;
        for (const COwnObject& o : cOwnObjects)
          definitions += o.name == word ? (o.to == UINT32_MAX ? 1 : 2) : 0;
        return definitions > 1;
      };
      // An interface header's (scope): also a choice (zstd.h's `((int)(sizeof(size_t) == 4 ?
      // ZSTD_WINDOWLOG_MAX_32 : ZSTD_WINDOWLOG_MAX_64))`) and another name of one of its enumerators
      // (`#define ZSTD_STRATEGY_MIN ZSTD_fast`), a constant of the enumeration's type.
      bool enumerator = false;
      if (scope && cScopeEnumerators.empty() && in.parsed)
        for (Decl* d : in.parsed->decls)
          if (d->kind == NodeKind::EnumDecl && !static_cast<EnumDecl*>(d)->isClass)
            for (Decl* e : static_cast<EnumDecl*>(d)->enumerators)
              cScopeEnumerators.insert(std::string(symbols.name(static_cast<EnumeratorDecl*>(e)->name)));
      for (size_t i = 0; i < body.size();)
      {
        char c = body[i];
        if (c == '"')
          return nullptr;
        if (isdigit((unsigned char)c) || (c == '.' && i + 1 < body.size() && isdigit((unsigned char)body[i + 1])))
        {
          size_t j = i;
          while (j < body.size() && (isIdentChar(body[j]) || body[j] == '.' ||
                                     ((body[j] == '+' || body[j] == '-') && (body[j - 1] == 'e' || body[j - 1] == 'E') && !(body[i] == '0' && j > i + 1 && (body[i + 1] == 'x' || body[i + 1] == 'X')))))
            ++j;
          value += body.substr(i, j - i);
          i = j;
          continue;
        }
        if (isalpha((unsigned char)c) || c == '_')
        {
          size_t j = i;
          while (j < body.size() && isIdentChar(body[j]))
            ++j;
          std::string word = body.substr(i, j - i);
          i = j;
          if (typeWords.count(word) || (scope && word == "size_t"))
            value += word;
          else if (cOwnConstant(word, depth + 1) || (cScopeConstants && cScopeConstants->count(word) && !scope))
          {
            value += word;
            enumerator = enumerator || scope; // (made of the interface's constants: `ZSTD_CHAINLOG_MIN ZSTD_HASHLOG_MIN`)
          }
          else if (scope && cScopeEnumerators.count(word))
          {
            value += word;
            enumerator = true;
          }
          else if ((macrosByPlace && macrosByPlace->count(word)) || definedOtherwise(word))
            return nullptr;
          else if (auto macro = objectMacros.find(word); macro != objectMacros.end() && macroHoldsAt(macro->first, own->from) && ++expansions < 64)
          {
            // (a header's macro: its text in its place, checked as this one's; as the
            // preprocessor substitutes it, without parentheses of its own)
            body = body.substr(0, i - word.size()) + macro->second + body.substr(i);
            i -= word.size();
          }
          else
            return nullptr;
          continue;
        }
        if (!strchr(" 	()+-*/%<>|&~!^", c) && !(scope && strchr("?:=", c)))
          return nullptr;
        value += c;
        ++i;
      }
      // a literal, a negative one, or parenthesized as a whole
      size_t a = value.find_first_not_of(" 	"), b = value.find_last_not_of(" 	");
      if (a == std::string::npos)
        return nullptr;
      value = value.substr(a, b - a + 1);
      bool atom = value.find_first_of(" 	()+*/%<>|&~!^") == std::string::npos &&
                  value.find('-', 1) == std::string::npos;
      bool wrapped = value.front() == '(' && value.back() == ')';
      if (wrapped)
        for (size_t k = 0, open = 0; k < value.size(); ++k)
        {
          open += value[k] == '(';
          open -= value[k] == ')';
          if (open == 0 && k + 1 < value.size())
            wrapped = false;
        }
      if ((!atom && !wrapped) || (value.find_first_of("0123456789") == std::string::npos && !enumerator))
        return nullptr;
      cOwnConstants[name] = value;
      return &cOwnConstants[name];
    }
    // C's `U32 const x`, `ZSTD_window_t const window`, `struct S const* s` (zstd writes its consts
    // after the type): `const U32 x`, the const first, as kpp's parse reads it after a type's name
    // only so (language/east_const_after_type_name, pending).
    void cWestConst()
    {
      for (uint32_t i = 0; i + 2 < toks.size(); ++i)
      {
        if (toks[i].getKind() != TokenKind::Identifier || !toks[i + 1].is(Kw::const_) || memberAccessAt(i) ||
            (i > 0 && toks[i - 1].is(P::ColonColon)))
          continue;
        // (`x const` is no expression in C: a name before const is a type's, or an empty macro's,
        // triostr.c's `TRIO_PUBLIC_STRING TRIO_CONST char *`, which is no east const, or one of attributes)
        if (cMacros && (cMacros->empty.count(std::string(spelling(i))) || cMacros->layoutAttributes.count(std::string(spelling(i))) ||
                        cMacros->noreturn.count(std::string(spelling(i)))))
          continue;
        // (nor a name before `const` and a type keyword: a declaration has one type, so the name is a macro's that keeps
        // its place, OpenSSL's `OSSL_DEPRECATEDIN_3_0 const struct rsa_st *EVP_PKEY_get0_RSA(...)`, GCC's deprecation in
        // its build and `extern` in a fallback, which the conversion writes out as the preprocessor did)
        if (const Token& next = toks[i + 2]; next.is(Kw::struct_) || next.is(Kw::union_) || next.is(Kw::enum_) ||
                                              next.is(Kw::void_) || next.is(Kw::bool_) || next.is(Kw::char_) ||
                                              next.is(Kw::wchar_t_) || next.is(Kw::short_) || next.is(Kw::int_) ||
                                              next.is(Kw::long_) || next.is(Kw::signed_) || next.is(Kw::unsigned_) ||
                                              next.is(Kw::float_) || next.is(Kw::double_))
          continue;
        uint32_t first = i;
        if (i > 0 && (toks[i - 1].is(Kw::struct_) || toks[i - 1].is(Kw::union_) || toks[i - 1].is(Kw::enum_)))
          first = i - 1;
        cInsertBefore(toks[first].offset, "const ");
        remove(endOffset(i), endOffset(i + 1) - endOffset(i));
        counts.add("C's consts after a type's name written before it");
      }
    }
    // C's array parameters are pointers (`U32 rep[ZSTD_REP_NUM]` is `U32* rep`): written so, in
    // function declarations and in function types (zstd's ZSTD_blockCompressor), where kpp keeps the
    // array (language/array_parameter_is_pointer, pending).
    void cArrayParameter(Decl* param)
    {
      if (param->kind != NodeKind::ParamDecl)
        return;
      auto* p = static_cast<ParamDecl*>(param);
      cArrayParametersIn(p->type);
      if (!p->type || p->type->kind != NodeKind::ArrayType || p->name == UINT32_MAX)
        return;
      for (uint32_t k = p->token; k + 1 < toks.size() && !toks[k].is(P::Comma) && !toks[k].is(P::RParen); ++k)
        if (toks[k].getKind() == TokenKind::Identifier && toks[k].id == p->name && toks[k + 1].is(P::LBracket))
        {
          uint32_t close = k + 1;
          int depth = 0;
          for (; close < toks.size(); ++close)
            if (toks[close].is(P::LBracket))
              ++depth;
            else if (toks[close].is(P::RBracket) && --depth == 0)
              break;
          if (close >= toks.size() || toks[close + 1].is(P::LBracket)) // (an array of arrays: left alone)
            return;
          cInsertBefore(toks[k].offset, "*");
          remove(endOffset(k), endOffset(close) - endOffset(k));
          counts.add("C array parameters written as pointers");
          return;
        }
    }
    void cArrayParametersIn(Type* t)
    {
      for (int depth = 0; t && depth < 16; ++depth)
      {
        if (t->kind == NodeKind::PointerType)
          t = static_cast<PointerType*>(t)->pointee;
        else if (t->kind == NodeKind::ConstType)
          t = static_cast<ConstType*>(t)->inner;
        else if (t->kind == NodeKind::FunctionType)
        {
          for (Decl* param : static_cast<FunctionType*>(t)->params)
            cArrayParameter(param);
          return;
        }
        else
          return;
      }
    }
    void cArrayParameters(Span<Decl*> decls)
    {
      for (Decl* d : decls)
      {
        if (d->kind == NodeKind::FunctionDecl)
          for (Decl* param : static_cast<FunctionDecl*>(d)->params)
            cArrayParameter(param);
        else if (d->kind == NodeKind::VariableDecl)
          cArrayParametersIn(static_cast<VariableDecl*>(d)->type);
        else if (d->kind == NodeKind::ClassDecl)
          cArrayParameters(static_cast<ClassDecl*>(d)->members);
        else if (d->kind == NodeKind::NamespaceDecl)
          cArrayParameters(static_cast<NamespaceDecl*>(d)->decls);
      }
    }
    // C's typedef of a function type, `typedef void stbi_write_func(void *context, void *data, int size);`
    // (stb_image_write's): `using stbi_write_func = void(void *context, void *data, int size);`, the
    // form kpp resolves (language/typedef_of_function_type, pending). Its name may be in parentheses, `typedef
    // void(k_handler_fn)(SDL_EVDEV_keyboard_state *kbd, ...);` (SDL3's evdev keyboard code), which go with it.
    void cFunctionTypedefs()
    {
      for (uint32_t i = 0; i + 4 < toks.size(); ++i)
      {
        if (!toks[i].is(Kw::typedef_))
          continue;
        uint32_t name = i + 1;
        while (name + 1 < toks.size() && !toks[name].is(P::Semi) && !toks[name].is(P::LBrace) && !toks[name].is(P::LParen) &&
               !(toks[name].getKind() == TokenKind::Identifier && toks[name + 1].is(P::LParen)))
          ++name;
        bool parenthesized = name > i + 1 && name + 3 < toks.size() && toks[name].is(P::LParen) &&
                             toks[name + 1].getKind() == TokenKind::Identifier && toks[name + 2].is(P::RParen) &&
                             toks[name + 3].is(P::LParen);
        if (parenthesized)
          ++name;
        uint32_t open = parenthesized ? name + 2 : name + 1;
        if (name == i + 1 || open >= toks.size() || toks[name].getKind() != TokenKind::Identifier || !toks[open].is(P::LParen))
          continue;
        uint32_t close = open;
        for (int depth = 0; close < toks.size(); ++close)
          if (toks[close].is(P::LParen))
            ++depth;
          else if (toks[close].is(P::RParen) && --depth == 0)
            break;
        if (close + 1 >= toks.size() || !toks[close + 1].is(P::Semi))
          continue;
        // (the name as written out: a rename of it moves to the using)
        std::string spelled(text.substr(toks[name].offset, toks[name].length));
        for (const Edit& e : edits)
          if (e.offset == toks[name].offset && e.length == toks[name].length)
            spelled = e.text;
        cReplace(toks[i].offset, toks[i].length, "using " + spelled + " =");
        cReplace(toks[name].offset, toks[name].length, "");
        if (parenthesized)
        {
          // (which the conversion of a parenthesized declarator name may have written as a space)
          cReplace(toks[name - 1].offset, toks[name - 1].length, "");
          cReplace(toks[name + 1].offset, toks[name + 1].length, "");
        }
        counts.add("C typedefs of function types written as using");
      }
    }
    // C's `(U64)(size_t)(oend-op)`, a cast of a cast of a parenthesized expression that the parse
    // may not have read as casts (size_t is no declared name for it): kpp reads `(T)(x)` before `(`
    // as a cast of the whole postfix expression, so the inner cast gets parentheses of its own:
    // `(U64)((size_t)(oend-op))`.
    void cCastChains()
    {
      for (uint32_t i = 0; i + 8 < toks.size(); ++i)
      {
        if (!toks[i].is(P::LParen) || toks[i + 1].getKind() != TokenKind::Identifier || !toks[i + 2].is(P::RParen) || !toks[i + 3].is(P::LParen) ||
            toks[i + 4].getKind() != TokenKind::Identifier || !toks[i + 5].is(P::RParen) || !toks[i + 6].is(P::LParen))
          continue;
        // (`f(a)(b)(c)` is calls: the first group must follow no name or `)`)
        if (i > 0 && (toks[i - 1].getKind() == TokenKind::Identifier || toks[i - 1].is(P::RParen) || toks[i - 1].is(P::RBracket)))
          continue;
        int depth = 0;
        for (uint32_t k = i + 6; k < toks.size(); ++k)
          if (toks[k].is(P::LParen))
            ++depth;
          else if (toks[k].is(P::RParen) && --depth == 0)
          {
            // (a postfix after it: C casts the whole postfix expression, which parenthesizeCastOperand writes
            // `(U64)(size_t)((x)->m)`; until 2026-12-02 `(T)(U)(x)++` was written `(T)((U)(x))++`)
            if (k + 1 < toks.size() && (toks[k + 1].is(P::Dot) || toks[k + 1].is(P::Arrow) || toks[k + 1].is(P::LBracket) || toks[k + 1].is(P::LParen) ||
                                        toks[k + 1].is(P::PlusPlus) || toks[k + 1].is(P::MinusMinus)))
              break;
            cInsertBefore(toks[i + 3].offset, "(");
            insert(endOffset(k), ")");
            counts.add("C casts of casts parenthesized");
            break;
          }
      }
    }
    // C's `*(png_const_bytep) & le` (libpng's byte order test): a cast of a unary expression, `&le`, whose operator is a
    // binary one's too (`&`, `*`, `+`, `-`), which a parse without the names' kinds reads as the binary operator after a
    // parenthesized name, and kpp too ("the type ... used as a value"). Where the name is a type, the unary expression
    // gets parentheses of its own, as C reads it: `*(png_const_bytep)(& le)`. Its extent is C's cast-expression (C11
    // 6.5.3, 6.5.4), cCastExpressionEnd's; one it cannot read is left to kpp's error.
    void cCastOfUnary(BinaryExpr* b)
    {
      if (b->isKeyword || !cAmbiguousUnary(P(b->op)))
        return;
      // (the parenthesized name ends the left side, under its unary operators and casts: `(byte_t) * (bytes_t) & le`,
      // whose `(byte_t) * (bytes_t)` the resolver made a cast, castFromBinary)
      Expr* left = b->lhs;
      while (left &&
             ((left->kind == NodeKind::UnaryExpr && !static_cast<UnaryExpr*>(left)->postfix) || left->kind == NodeKind::CastExpr))
        left = left->kind == NodeKind::UnaryExpr ? static_cast<UnaryExpr*>(left)->operand : static_cast<CastExpr*>(left)->operand;
      if (!left || left->kind != NodeKind::ParenExpr)
        return;
      Expr* inner = static_cast<ParenExpr*>(left)->inner;
      if (!inner || inner->kind != NodeKind::NameExpr)
        return;
      Decl* d = static_cast<NameExpr*>(inner)->resolved;
      if (!d || !(d->kind == NodeKind::ClassDecl || d->kind == NodeKind::EnumDecl || d->kind == NodeKind::UsingAliasDecl ||
                  (d->kind == NodeKind::VariableDecl && (d->flags & DF_Typedef))))
        return;
      uint32_t op = inner->token + 2; // (after the name and its `)`)
      if (inner->token == 0 || op + 1 >= toks.size() || !toks[inner->token - 1].is(P::LParen) ||
          !toks[inner->token + 1].is(P::RParen) || toks[op].getKind() != TokenKind::Punctuator || P(toks[op].id) != P(b->op))
        return;
      std::vector<std::pair<uint32_t, uint32_t>> casts{{op, 0}};
      uint32_t last = cCastExpressionEnd(op, casts);
      if (last == UINT32_MAX)
        return;
      casts[0].second = last;
      for (const auto& [first, end] : casts)
      {
        cInsertBefore(toks[first].offset, "(");
        insert(endOffset(end), ")");
        counts.add("C casts of unary expressions parenthesized");
      }
    }
    // A unary operator that is a binary one's too, which reads `(T) op x` as a binary expression where T is not known as a type.
    static bool cAmbiguousUnary(P op) { return op == P::Amp || op == P::Star || op == P::Plus || op == P::Minus; }
    // The last token of C's cast-expression that starts at token k (C11 6.5.4: unary operators, casts, then a postfix
    // expression: a name, a literal or a parenthesized expression, then `.`, `->`, `[]`, `()`, `++`, `--`), or UINT32_MAX
    // where it is not one this reads (sizeof, a compound literal, a parenthesized name that is not a type before an
    // operand). Each cast in it whose operand starts with an ambiguous unary operator (cAmbiguousUnary) is added to casts,
    // its operand's first and last tokens.
    uint32_t cCastExpressionEnd(uint32_t k, std::vector<std::pair<uint32_t, uint32_t>>& casts)
    {
      auto prefix = [&](uint32_t t)
      {
        return toks[t].is(P::Amp) || toks[t].is(P::Star) || toks[t].is(P::Plus) || toks[t].is(P::Minus) || toks[t].is(P::Bang) ||
               toks[t].is(P::Tilde) || toks[t].is(P::PlusPlus) || toks[t].is(P::MinusMinus);
      };
      auto operandStart = [&](uint32_t t)
      {
        TokenKind kind = toks[t].getKind();
        return kind == TokenKind::Identifier || kind == TokenKind::Number || kind == TokenKind::String ||
               kind == TokenKind::Char || toks[t].is(P::LParen) || prefix(t);
      };
      while (k < toks.size() && prefix(k))
        ++k;
      if (k >= toks.size())
        return UINT32_MAX;
      uint32_t last = k;
      if (toks[k].is(P::LParen))
      {
        last = closingParenToken(k);
        if (last == UINT32_MAX)
          return UINT32_MAX;
        std::string name = last == k + 2 && toks[k + 1].getKind() == TokenKind::Identifier ? std::string(spelling(k + 1)) : "";
        if (!name.empty() && last + 1 < toks.size() && operandStart(last + 1) &&
            !(programNames && programNames->valueNames.count(name) && !programNames->typeNames.count(name)))
        {
          // `(name)` before an operand: a cast where the name is a type (and its operand a cast-expression, with no postfix
          // part of the cast's own), a parenthesized value where it is a value's only, else not read here
          if (!isTypeName(name))
            return UINT32_MAX;
          uint32_t operand = last + 1;
          size_t at = casts.size();
          if (cAmbiguousUnary(P(toks[operand].id)) && toks[operand].getKind() == TokenKind::Punctuator)
            casts.push_back({operand, 0});
          uint32_t end = cCastExpressionEnd(operand, casts);
          if (end == UINT32_MAX)
            return UINT32_MAX;
          if (at < casts.size() && casts[at].first == operand)
            casts[at].second = end;
          return end;
        }
      }
      else if (toks[k].getKind() != TokenKind::Identifier && toks[k].getKind() != TokenKind::Number &&
               toks[k].getKind() != TokenKind::String && toks[k].getKind() != TokenKind::Char)
        return UINT32_MAX;
      for (;;)
      {
        uint32_t next = last + 1;
        if (next >= toks.size())
          return last;
        if ((toks[next].is(P::Dot) || toks[next].is(P::Arrow)) && next + 1 < toks.size() &&
            toks[next + 1].getKind() == TokenKind::Identifier)
          last = next + 1;
        else if (toks[next].is(P::LBracket) || toks[next].is(P::LParen))
        {
          uint32_t close = next;
          for (int depth = 0; close < toks.size(); ++close)
            if (toks[close].is(P::LBracket) || toks[close].is(P::LParen))
              ++depth;
            else if ((toks[close].is(P::RBracket) || toks[close].is(P::RParen)) && --depth == 0)
              break;
          if (close >= toks.size())
            return UINT32_MAX;
          last = close;
        }
        else if (toks[next].is(P::PlusPlus) || toks[next].is(P::MinusMinus))
          last = next;
        else
          return last;
      }
    }
    // Whether offset is directly inside a struct's or union's body (a member's declaration).
    bool inClassBody(uint32_t offset) const
    {
      const ScopeRange* innermost = nullptr;
      for (const ScopeRange& r : scopeRanges)
        if (r.begin <= offset && offset < r.end && (!innermost || r.begin >= innermost->begin))
          innermost = &r;
      return innermost && innermost->classBody;
    }
    // What a value is assigned to, by its first and last tokens (cConvertPointer's spelling by decltype): none by default.
    struct CAssigned
    {
      CAssigned() : first(UINT32_MAX), last(UINT32_MAX) {} // (no default initializers: a default argument of the class's)
      CAssigned(uint32_t first, uint32_t last) : first(first), last(last) {}
      uint32_t first, last;
    };
    // value converted to target as C converts it on assignment: a void* to an object pointer
    // gets the cast kpp needs, and so do an integer division for a floating target and an
    // integer for an enumeration.
    // (targetSide: whose the target is where it points to a struct each driver defines, cDriverSideOf: a local's, a
    // parameter's, a member's of the driver's own structs are this file's driver's. assigned: the tokens, first and last,
    // of what target is the type of, an assignment's left side or a declaration's name, cConvertPointer's spelling of a
    // type the cast could not name.)
    void cConvert(Expr* value, Type* target, CDriverSide targetSide = CDriverSide::Driver, CAssigned assigned = {})
    {
      if (!value || !target)
        return;
      if (cDriverValueCast(value, target, targetSide))
        return;
      if (cIntegerDivisionToFloating(value, target) || cIntegerToEnumeration(value, target) ||
          cZeroMacroToNullPointer(value, target))
        return;
      cConvertPointer(value, target, targetSide, assigned);
    }
    // C: a system header's object-like macro whose body is an integer 0 (X11's `#define None 0L`), given to or compared
    // with a pointer, where C takes it for a null pointer constant (C11 6.3.2.3), written nullptr: kpp's C import has the
    // macro as an integer constant, which is no pointer ("an integer 0 is no pointer: write nullptr"). SDL3's X11
    // toolkit tests `data->ctx == None` of a GC, a pointer; X11's other uses of None, for an XID, an integer, stay.
    bool cZeroMacroToNullPointer(Expr* value, Type* target)
    {
      Type* bare = cBare(target);
      if (!preprocessed || !bare || bare->kind != NodeKind::PointerType)
        return false;
      while (value && value->kind == NodeKind::ParenExpr)
        value = static_cast<ParenExpr*>(value)->inner;
      if (!value || value->kind != NodeKind::NameExpr)
        return false;
      auto* name = static_cast<NameExpr*>(value);
      if (name->resolved || name->name.global || name->name.parts.size() != 1 || name->name.parts[0].symbol == UINT32_MAX ||
          name->token >= toks.size())
        return false;
      std::string spelled(symbols.name(name->name.parts[0].symbol));
      auto macro = preprocessed->defined.find(spelled);
      if (macro == preprocessed->defined.end() || !preprocessed->systemDefined.count(spelled))
        return false;
      std::string body; // (0, 0L, (0): zeros and a suffix, in parentheses or not)
      for (char c : macro->second)
        if (c != ' ' && c != '\t' && c != '(' && c != ')')
          body += c;
      size_t suffix = body.find_first_not_of('0');
      if (body.empty() || suffix == 0 || (suffix != std::string::npos && body.find_first_not_of("uUlL", suffix) != body.npos))
        return false;
      replace(toks[name->token].offset, toks[name->token].length, "nullptr");
      counts.add("C system macros of an integer 0 given to or compared with a pointer written nullptr (C)");
      return true;
    }
    // Whether a C expression is a string literal, or a conditional one of whose values is one (`window->title ?
    // window->title : ""`), or the name of a macro whose text is one, the macros it names written out as the conversion
    // writes them (cMacroTextAt), in parentheses or not: OpenSSL gives core_names.h's `#define OSSL_DIGEST_NAME_SHA1
    // "SHA1"` to an OSSL_ITEM's `void *ptr` (`{ NID_sha1, OSSL_DIGEST_NAME_SHA1 }`), and its `#define
    // OSSL_KDF_PARAM_DIGEST OSSL_ALG_PARAM_DIGEST` is a string too. C types a literal char[N], whose characters the
    // program must not change but may point to as a `char *`, kpp as C++ does, const char[N]. The address of one of its
    // characters counts too: OpenSSL's test_test.c `TEST_str_eq(p = &("123456"[1]), "23456")` of its `char *p`.
    bool cStringLiteral(Expr* e)
    {
      while (e && e->kind == NodeKind::ParenExpr)
        e = static_cast<ParenExpr*>(e)->inner;
      if (!e)
        return false;
      if (e->kind == NodeKind::ConditionalExpr)
        return cStringLiteral(static_cast<ConditionalExpr*>(e)->then) || cStringLiteral(static_cast<ConditionalExpr*>(e)->else_);
      if (auto* u = e->kind == NodeKind::UnaryExpr ? static_cast<UnaryExpr*>(e) : nullptr)
      {
        Expr* operand = u->operand;
        while (operand && operand->kind == NodeKind::ParenExpr)
          operand = static_cast<ParenExpr*>(operand)->inner;
        return !u->isKeyword && !u->postfix && P(u->op) == P::Amp && operand && operand->kind == NodeKind::IndexExpr &&
               cStringLiteral(static_cast<IndexExpr*>(operand)->base);
      }
      if (e->kind == NodeKind::NameExpr)
      {
        auto* name = static_cast<NameExpr*>(e);
        // (a name the parse took for another file's type is a macro's of this file, cDeclaresType)
        if ((name->resolved && !cDeclaresType(name->resolved)) || name->name.global || name->name.parts.size() != 1 ||
            name->name.parts[0].symbol == UINT32_MAX || e->token >= toks.size())
          return false;
        std::string written(symbols.name(name->name.parts[0].symbol));
        if (written == "__FILE__" || written == "__FILE_NAME__")
          return true;
        // (macros.h's `#define OPENSSL_FILE __FILE__`: the file's name, as the conversion writes it)
        std::optional<std::string> text = cMacroTextAt(written, toks[e->token].offset);
        return text && isStringLiterals(withoutOuterParentheses(withFileAndLine(*text, toks[e->token].offset)));
      }
      if (e->kind == NodeKind::CallExpr)
      {
        // (a function-like macro's use, which the conversion writes as its expansion: macros.h's `#define
        // OPENSSL_MSTR(x) OPENSSL_MSTR_HELPER(x)`, `#x`, rand_lib.c's `OPENSSL_MSTR(OPENSSL_DEFAULT_SEED_SRC)`)
        std::optional<std::string> text = cMacroUseText(e);
        return text && isStringLiterals(withoutOuterParentheses(*text));
      }
      return e->kind == NodeKind::LiteralExpr && static_cast<LiteralExpr*>(e)->literalKind == TokenKind::String;
    }
    // The text a call of a function-like macro, the file's own or a header's (a local macro), is written as where the
    // parse reads the call e (expandMacro, as run() expands the use), or nothing where e is no such call.
    std::optional<std::string> cMacroUseText(const Expr* e)
    {
      if (!e || e->kind != NodeKind::CallExpr)
        return std::nullopt;
      const Expr* callee = static_cast<const CallExpr*>(e)->callee;
      if (!callee || callee->kind != NodeKind::NameExpr || static_cast<const NameExpr*>(callee)->resolved)
        return std::nullopt;
      uint32_t i = callee->token;
      if (i + 1 >= toks.size() || toks[i].getKind() != TokenKind::Identifier || !toks[i + 1].is(P::LParen))
        return std::nullopt;
      const LocalMacro* lm = localMacroAt(std::string(spelling(i)), toks[i].offset);
      if (!lm)
        lm = aliasedFunctionMacroAt(i);
      if (!lm)
        return std::nullopt;
      // the arguments: the texts between top-level commas, up to the matching ')' (as the token pass collects them)
      std::vector<std::string> args;
      uint32_t j = i + 2, argStart = j;
      for (int depth = 0;; ++j)
      {
        if (j >= toks.size() || toks[j].getKind() == TokenKind::End)
          return std::nullopt;
        const Token& t = toks[j];
        if (t.is(P::LParen) || t.is(P::LBracket) || t.is(P::LBrace))
          ++depth;
        else if (t.is(P::RParen) || t.is(P::RBracket) || t.is(P::RBrace))
        {
          if (depth == 0)
            break;
          --depth;
        }
        else if (t.is(P::Comma) && depth == 0)
        {
          args.push_back(j > argStart ? std::string(text.substr(toks[argStart].offset, endOffset(j - 1) - toks[argStart].offset)) : std::string());
          argStart = j + 1;
        }
      }
      if (!toks[j].is(P::RParen))
        return std::nullopt;
      if (j > argStart || !args.empty())
        args.push_back(j > argStart ? std::string(text.substr(toks[argStart].offset, endOffset(j - 1) - toks[argStart].offset)) : std::string());
      if (!argumentsFit(*lm, args.size()))
        return std::nullopt;
      return expandMacro(*lm, args, toks[i].offset);
    }
    // The function a macro's text names as its value, where that is a name alone, in parentheses or a comma
    // expression's right operand, `(e, f)`: a system function, this file's or the library's, or none. OpenSSL's radix
    // tests call their script steps through `#define OPGEN(n) (opgen_set_line(ctx, __FILE__, __LINE__), opgen_##n)`,
    // `#define OP_PUSH_P(v) OPGEN(PUSH_P)(ctx, (v))`, a call of opgen_PUSH_P.
    FunctionDecl* cFunctionNamedByText(std::string text) const
    {
      for (;;)
      {
        text = withoutOuterParentheses(std::move(text));
        size_t comma = std::string::npos;
        for (size_t k = 0, nesting = 0; k < text.size(); ++k)
        {
          char c = text[k];
          if (size_t end = commentEnd(text, k); end != std::string::npos)
            k = end - 1; // (a comment: no commas, no literals)
          else if (c == '"' || c == '\'')
          {
            for (++k; k < text.size() && text[k] != c; ++k)
              if (text[k] == '\\')
                ++k;
          }
          else if (c == '(' || c == '[' || c == '{')
            ++nesting;
          else if ((c == ')' || c == ']' || c == '}') && nesting > 0)
            --nesting;
          else if (c == ',' && nesting == 0)
            comma = k;
        }
        if (comma == std::string::npos)
          break;
        text.erase(0, comma + 1);
      }
      if (text.empty() || isdigit((unsigned char)text[0]) ||
          !std::all_of(text.begin(), text.end(), [](char c) { return isalnum((unsigned char)c) || c == '_'; }))
        return nullptr;
      if (cSystemDeclarations)
        if (auto declared = cSystemDeclarations->find(text); declared != cSystemDeclarations->end())
          return declared->second;
      if (FunctionDecl* own = cOwnFunction(text))
        return own;
      return cLibraryFunction(text);
    }
    // The function a callee that is a function-like macro's use expands to the name of (cFunctionNamedByText): radix's
    // `OPGEN(PUSH_P)(ctx, p)`; or none.
    FunctionDecl* cFunctionOfMacroUse(const Expr* callee)
    {
      std::optional<std::string> text = cMacroUseText(callee);
      return text ? cFunctionNamedByText(*text) : nullptr;
    }
    // The types that a function-like macro's body gives its parameters to, by the parameter's index: where the body
    // gives one whole, `p` or `(p)`, to a call of a function the conversion knows (a system one, cSystemDeclarations,
    // the library's, cLibraryFunction, this file's, cOwnFunction, another such macro's, or one that another macro's use
    // names, `M(x)(...)`, cFunctionNamedByText), that function's parameter's type. C converts the argument there as on
    // assignment, kpp with a cast, which goes on the use's argument, whose
    // tokens the use keeps (LocalMacroUse): x509_vfy.c gives its void* other_ctx to safestack.h's `#define
    // sk_X509_num(sk) OPENSSL_sk_num(ossl_check_const_X509_sk_type(sk))`, whose function takes a `const STACK_OF(X509)
    // *`. Where the use is a value of the braces of a struct, braced, a body that is braces, `{ (key), (type), (addr),
    // (sz), OSSL_PARAM_UNMODIFIED }` (params.h's OSSL_PARAM_DEFN), or one call of a macro whose body is, gives the
    // parameter that is a value whole its member's type: kmac_prov.c's `OSSL_PARAM_utf8_string("digest",
    // OSSL_DIGEST_NAME_KECCAK_KMAC128, sizeof(...))` gives a string to the OSSL_PARAM's `void *data`. A parameter given
    // to two types, quoted or pasted (`#p`, `p##_x`), or used anywhere else in the body (`sizeof(p)`, `p->x`, `&p`,
    // which the cast would change) has none. (braces: set where the body is braces, or one call of a macro whose body
    // is.)
    std::map<size_t, Type*> cMacroParameterTargets(const LocalMacro& m, uint32_t offset, int depth = 0, ClassDecl* braced = nullptr,
                                                   bool* braces = nullptr)
    {
      std::map<size_t, Type*> targets;
      if (depth > 4)
        return targets;
      std::string b = directiveWithoutComments(m.body);
      auto parameter = [&](std::string_view word) -> size_t
      {
        for (size_t k = 0; k < m.params.size(); ++k)
          if (m.params[k] == word)
            return k;
        return SIZE_MAX;
      };
      // (the parameter an argument is, without the white space and the parentheses around it)
      auto whole = [&](std::string text) { return parameter(withoutOuterParentheses(std::move(text))); };
      std::set<size_t> refused;
      std::map<size_t, int> occurrences, typed; // (each parameter's uses in the body, and those given a type)
      auto give = [&](size_t p, Type* type)
      {
        ++typed[p];
        if (auto [t, fresh] = targets.emplace(p, type); !fresh && cSpelling(t->second) != cSpelling(type))
          refused.insert(p);
      };
      // the text from from to the bracket that closes the one there (its index), or npos; and its parts between
      // top-level commas
      auto closing = [&](size_t from) -> size_t
      {
        for (int nesting = 0; from < b.size(); ++from)
        {
          char d = b[from];
          if (d == '"' || d == '\'')
          {
            for (++from; from < b.size() && b[from] != d; ++from)
              if (b[from] == '\\')
                ++from;
            continue;
          }
          if (d == '(' || d == '[' || d == '{')
            ++nesting;
          else if ((d == ')' || d == ']' || d == '}') && --nesting == 0)
            return from;
        }
        return std::string::npos;
      };
      auto parts = [&](size_t open, size_t close)
      {
        std::vector<std::string> out;
        size_t start = open + 1;
        for (size_t k = start; k < close; ++k)
        {
          char d = b[k];
          if (d == '"' || d == '\'')
          {
            for (++k; k < close && b[k] != d; ++k)
              if (b[k] == '\\')
                ++k;
            continue;
          }
          if (d == '(' || d == '[' || d == '{')
            k = closing(k);
          else if (d == ',')
          {
            out.push_back(b.substr(start, k - start));
            start = k + 1;
          }
          if (k == std::string::npos)
            return std::vector<std::string>();
        }
        out.push_back(b.substr(start, close - start));
        return out;
      };
      size_t first = b.find_first_not_of(" \t\r\n"), last = b.find_last_not_of(" \t\r\n");
      if (first != std::string::npos && b[first] == '{' && closing(first) == last)
      {
        if (braces)
          *braces = true;
        std::vector<Type*> types;
        if (braced && cInitializedMembers(braced, types))
        {
          std::vector<std::string> values = parts(first, last);
          for (size_t v = 0; v < values.size() && v < types.size(); ++v)
            if (size_t p = whole(values[v]); p != SIZE_MAX)
              give(p, types[v]);
        }
      }
      for (size_t i = 0; i < b.size();)
      {
        char c = b[i];
        if (c == '"' || c == '\'')
        {
          for (++i; i < b.size() && b[i] != c; ++i)
            if (b[i] == '\\')
              ++i;
          ++i;
          continue;
        }
        if (c == '#')
        {
          // (`#p`, `p ## x`, `x ## p`: the parameters next to it)
          size_t before = i;
          while (before > 0 && isspace((unsigned char)b[before - 1]))
            --before;
          size_t start = before;
          while (start > 0 && isIdentChar(b[start - 1]))
            --start;
          if (start < before)
            if (size_t k = parameter(std::string_view(b).substr(start, before - start)); k != SIZE_MAX)
              refused.insert(k);
          size_t after = i + 1;
          while (after < b.size() && (b[after] == '#' || isspace((unsigned char)b[after])))
            ++after;
          size_t end = after;
          while (end < b.size() && isIdentChar(b[end]))
            ++end;
          if (end > after)
            if (size_t k = parameter(std::string_view(b).substr(after, end - after)); k != SIZE_MAX)
              refused.insert(k);
          i = after;
          continue;
        }
        if (isdigit((unsigned char)c))
        {
          // (a number, whose letters name nothing: `0x7f`, `1e5`, `10UL`)
          while (i < b.size() && (isIdentChar(b[i]) || b[i] == '.'))
            ++i;
          continue;
        }
        if (!(isalpha((unsigned char)c) || c == '_'))
        {
          ++i;
          continue;
        }
        size_t j = i;
        while (j < b.size() && isIdentChar(b[j]))
          ++j;
        std::string name = b.substr(i, j - i);
        size_t at = i;
        i = j;
        if (size_t k = parameter(name); k != SIZE_MAX)
        {
          ++occurrences[k];
          continue;
        }
        size_t open = j;
        while (open < b.size() && isspace((unsigned char)b[open]))
          ++open;
        if (open >= b.size() || b[open] != '(')
          continue;
        // the call's arguments, between top-level commas, to the `)` that closes it
        size_t close = closing(open);
        if (close == std::string::npos || b[close] != ')')
          continue;
        std::vector<std::string> args = parts(open, close);
        // the callee's parameters: another macro's targets (the braces' too where the call is the whole body), or a
        // function's
        std::map<size_t, Type*> inner;
        FunctionDecl* f = nullptr;
        if (const LocalMacro* nested = localMacroAt(name, offset))
        {
          bool entire = at == first && close == last;
          inner = cMacroParameterTargets(*nested, offset, depth + 1, entire ? braced : nullptr, entire ? braces : nullptr);
        }
        else if (auto declared = cSystemDeclarations ? cSystemDeclarations->find(name) : std::map<std::string, FunctionDecl*>::const_iterator();
                 cSystemDeclarations && declared != cSystemDeclarations->end())
          f = declared->second;
        else if (!(f = cOwnFunction(name)))
          f = cLibraryFunction(name);
        for (size_t a = 0; a < args.size(); ++a)
        {
          size_t p = whole(args[a]);
          if (p == SIZE_MAX)
            continue;
          Type* type = nullptr;
          if (auto t = inner.find(a); t != inner.end())
            type = t->second;
          else if (f && a < f->params.size() && f->params[a]->kind == NodeKind::ParamDecl)
            type = cParameterType(static_cast<ParamDecl*>(f->params[a])->type);
          if (type)
            give(p, type);
        }
        // (and a call of what a macro's use expands to where it names a function, `M(x)(...)`, cFunctionNamedByText:
        // radix's `#define OP_PUSH_P(v) OPGEN(PUSH_P)(ctx, (v))`)
        size_t then = b.find_first_not_of(" \t\r\n", close + 1);
        const LocalMacro* expanded = then != std::string::npos && b[then] == '(' ? localMacroAt(name, offset) : nullptr;
        if (size_t thenClose = expanded && argumentsFit(*expanded, args.size()) ? closing(then) : std::string::npos;
            thenClose != std::string::npos && b[thenClose] == ')')
          if (FunctionDecl* called = cFunctionNamedByText(expandMacro(*expanded, args, offset)))
          {
            std::vector<std::string> calledArgs = parts(then, thenClose);
            for (size_t a = 0; a < calledArgs.size() && a < called->params.size(); ++a)
              if (size_t p = whole(calledArgs[a]); p != SIZE_MAX && called->params[a]->kind == NodeKind::ParamDecl)
                if (Type* type = cParameterType(static_cast<ParamDecl*>(called->params[a])->type))
                  give(p, type);
          }
      }
      for (const auto& [k, n] : occurrences)
        if (typed[k] != n)
          refused.insert(k);
      for (size_t k : refused)
        targets.erase(k);
      return targets;
    }
    // Whether a macro's text is an integer literal, signed or in parentheses or not (`2`, `(-1)`, `0x10UL`).
    static bool cIntegerText(const std::string& text)
    {
      std::string t = withoutOuterParentheses(text);
      if (!t.empty() && (t[0] == '-' || t[0] == '+'))
        t = withoutOuterParentheses(t.substr(1));
      bool hex = t.size() > 2 && t[0] == '0' && (t[1] == 'x' || t[1] == 'X');
      size_t k = hex ? 2 : 0, digits = k;
      while (k < t.size() && (hex ? isxdigit((unsigned char)t[k]) : isdigit((unsigned char)t[k])))
        ++k;
      if (k == digits)
        return false;
      while (k < t.size() && (t[k] == 'u' || t[k] == 'U' || t[k] == 'l' || t[k] == 'L'))
        ++k;
      return k == t.size();
    }
    // A pointer value converted to the pointer type target as C converts it on assignment, where kpp asks for the cast:
    // a void* to an object pointer (to a type a macro spells too, curl's `#define curl_thread_t pthread_t *`), and a
    // pointer to const to an object pointer to non-const (OpenSSL 3's EVP_PKEY_get0_RSA returns a `const RSA*`, which
    // curl gives its `RSA *rsa`: C converts it, warning of the qualifier it drops), a void* and a pointer to a function
    // to each other, as C compilers convert them (an extension of C that POSIX's dlsym needs: SDL3's SDL_LoadFunction
    // returns `dlsym(handle, name)` as its SDL_FunctionPointer, which its callers keep in a `void *`), and a string
    // literal to a pointer to non-const (cStringLiteral: SDL3's `char *title = window->title ? window->title : "";`,
    // `info.path = "nintendo_joycons_combined";`). The cast is to the
    // target's type without the target's own const (`T* const p = v;`: a cast to T*, a cast's value has no const).
    // A pointer to an unnamed struct (`struct { ... } *slots;`) has no name the cast could write, the parser's
    // (`__anon2c9a07e4_3`) none the program has, and a pointer to a function declared without a typedef has no spelling of
    // cSpelling's (SDL3's tray keeps `dlsym(libappindicator, "app_indicator_new")` in its `static AppIndicator
    // *(*app_indicator_new)(...)`): assigned, the expression or the declaration's name it is the type of, gives it,
    // `(decltype(item->slots))`, `(decltype(app_indicator_new))`, once the edits inside it are known (cDecltypeCasts);
    // elsewhere it stays, an error.
    void cConvertPointer(Expr* value, Type* target, CDriverSide targetSide = CDriverSide::Driver, CAssigned assigned = {})
    {
      if (!value || !target)
        return;
      Type* type = cTypeOf(value);
      const char* label = nullptr;
      if (cIsVoidPointer(type) && (cIsObjectPointer(target) || cMacroObjectPointer(target, toks[cFirstToken(value)].offset)))
        label = "void* converted to object pointers with a cast (C)";
      else if (cIsObjectPointer(type) && cIsObjectPointer(target) && cPointsToConst(type) && !cPointsToConst(target))
        label = "pointers to const given to pointers to non-const, cast as C converts them (C)";
      else if ((cIsVoidPointer(type) && cIsFunctionPointer(target)) ||
               (cIsVoidPointer(target) && cIsFunctionAddress(value, cIsFunctionPointer(type))))
        label = "void* and pointers to functions converted to each other with a cast (C)";
      else if ((cIsObjectPointer(target) || cIsVoidPointer(target)) && !cPointsToConst(target) && cStringLiteral(value))
        label = "string literals given to pointers to non-const, cast as C converts them (C)";
      if (!label)
        return;
      std::string spelled = cDriverSpelling(cWithoutQualifiers(target), targetSide);
      auto [first, last] = assigned;
      bool unnamed = spelled.empty() || spelled.find("__anon") != std::string::npos;
      if (unnamed && first < toks.size() && last < toks.size() && first <= last)
        cDecltypeCasts.push_back({value, toks[first].offset, endOffset(last), label});
      else
        cWriteCast(value, cTagHiddenByVariable(target, spelled), label);
    }
    // A cast's type with its tag's keyword where a variable has the tag's name, the walked function's (a parameter, a
    // local) or the file's, which names the variable in its scope, in C as in kpp: OpenSSL's tls13tickettest.c
    // `struct stats *stats = SSL_get_ex_data(ssl, stats_idx);`, cast `(struct stats*)`, where `(stats*)` is the
    // variable times what follows ("'stats' is a variable, not a type"), the variable's own initializer and every
    // cast of the function after it. The tag is the struct, union or enumeration the type points to (through pointers
    // and const, not a typedef, whose name the cast cannot give a keyword). (A cast before the variable's declaration
    // gets the keyword too, as C allows.)
    std::set<uint32_t> cFunctionVariables, cFileVariables; // (their names' symbols: cVariablesOf)
    std::string cTagHiddenByVariable(Type* target, std::string spelled)
    {
      Type* t = cWithoutQualifiers(target);
      while (t && (t->kind == NodeKind::PointerType || t->kind == NodeKind::ConstType))
        t = t->kind == NodeKind::PointerType ? static_cast<PointerType*>(t)->pointee
                                             : static_cast<ConstType*>(t)->inner;
      if (!t || t->kind != NodeKind::NamedType)
        return spelled;
      auto* named = static_cast<NamedType*>(t);
      if (named->name.global || named->name.parts.size() != 1 || named->name.parts[0].symbol == UINT32_MAX)
        return spelled;
      uint32_t symbol = named->name.parts[0].symbol;
      if (!cFunctionVariables.count(symbol) && !cFileVariables.count(symbol))
        return spelled;
      Decl* tag = cNamedTypeDecl(named);
      const char* keyword = !tag                                                ? nullptr
                            : tag->kind == NodeKind::EnumDecl                  ? "enum "
                            : tag->kind != NodeKind::ClassDecl                 ? nullptr
                            : static_cast<ClassDecl*>(tag)->keyword == Kw::union_ ? "union "
                                                                                  : "struct ";
      if (!keyword)
        return spelled;
      std::string name(symbols.name(symbol));
      for (size_t at = spelled.find(name); at != std::string::npos; at = spelled.find(name, at + 1))
        if ((at == 0 || !isIdentChar(spelled[at - 1])) &&
            (at + name.size() == spelled.size() || !isIdentChar(spelled[at + name.size()])))
        {
          spelled.insert(at, keyword);
          counts.add("casts to a struct a variable's name hides written with its keyword (C)");
          break;
        }
      return spelled;
    }
    // The names of the variables a function declares (its parameters, its locals: f set), or of a file's at its scope.
    static void cVariablesOf(FunctionDecl* f, Span<Decl*> fileDecls, std::set<uint32_t>& names)
    {
      auto add = [&](Node* n)
      {
        if (n->kind == NodeKind::VariableDecl && !(static_cast<VariableDecl*>(n)->flags & DF_Typedef) &&
            !static_cast<VariableDecl*>(n)->name.empty())
          names.insert(static_cast<VariableDecl*>(n)->name.last().symbol);
        else if (n->kind == NodeKind::ParamDecl && static_cast<ParamDecl*>(n)->name != UINT32_MAX)
          names.insert(static_cast<ParamDecl*>(n)->name);
      };
      if (!f)
      {
        for (Decl* d : fileDecls)
          add(d);
        return;
      }
      for (Decl* p : f->params)
        add(p);
      if (f->body)
        forEachNode(f->body, add);
    }
    // A cast cConvertPointer writes once the edits inside the expression its type is spelled from are known (run()).
    struct CDecltypeCast
    {
      Expr* value;
      uint32_t assignedBegin, assignedEnd;
      const char* label;
    };
    std::vector<CDecltypeCast> cDecltypeCasts;
    // Whether t is a pointer to a const type (a typedef's const too).
    bool cPointsToConst(Type* t) const
    {
      t = cBare(t);
      if (!t || t->kind != NodeKind::PointerType)
        return false;
      for (Type* p = cUnaliased(static_cast<PointerType*>(t)->pointee); p && p->kind == NodeKind::ConstType; p = cUnaliased(static_cast<ConstType*>(p)->inner))
        if (static_cast<ConstType*>(p)->isConst)
          return true;
      return false;
    }
    // Whether target is a type an object-like macro spells, which the conversion writes out, that is an object pointer:
    // curl's `#define curl_thread_t pthread_t *`, the type of its `curl_thread_t t = malloc(sizeof(pthread_t));`.
    bool cMacroObjectPointer(Type* target, uint32_t offset)
    {
      Type* bare = cWithoutQualifiers(target);
      if (!bare || bare->kind != NodeKind::NamedType || static_cast<NamedType*>(bare)->resolved)
        return false;
      std::string spelled = cSpelling(bare);
      if (spelled.empty())
        return false;
      std::string written = cMacrosWrittenOut(spelled, offset), compact;
      for (char c : written)
        if (!isspace((unsigned char)c))
          compact += c;
      return written != spelled && !compact.empty() && compact.back() == '*' && compact != "void*" && compact != "constvoid*" &&
             compact != "voidconst*";
    }
    // The enumeration a type names, through typedefs (SDL's `typedef enum SDL_IOWhence {...} SDL_IOWhence`; a system
    // header's, PulseAudio's pa_stream_flags_t), or null.
    EnumDecl* cEnumerationOf(Type* t) const
    {
      t = cBare(t);
      if (!t || t->kind != NodeKind::NamedType)
        return nullptr;
      Decl* d = cNamedTypeDecl(static_cast<NamedType*>(t));
      return d && d->kind == NodeKind::EnumDecl ? static_cast<EnumDecl*>(d) : nullptr;
    }
    // Whether a C expression is an integer constant written as one: a literal, signed or parenthesized (kpp takes a
    // constant that fits where C++ refuses a variable's value).
    static bool cIntegerLiteral(Expr* e)
    {
      while (e && (e->kind == NodeKind::ParenExpr ||
                   (e->kind == NodeKind::UnaryExpr && !static_cast<UnaryExpr*>(e)->isKeyword &&
                    (P(static_cast<UnaryExpr*>(e)->op) == P::Minus || P(static_cast<UnaryExpr*>(e)->op) == P::Plus))))
        e = e->kind == NodeKind::ParenExpr ? static_cast<ParenExpr*>(e)->inner : static_cast<UnaryExpr*>(e)->operand;
      return e && e->kind == NodeKind::LiteralExpr;
    }
    // An integer, or another enumeration's value, given to an enumeration (SDL_mixer's opus decoder passes its int
    // whence to `SDL_SeekIO(io, offset, whence)`, whose parameter is an SDL_IOWhence): C converts it as it is, kpp, as
    // C++, asks for the cast that says it is meant (a literal's too), which is written. Not the enumeration's own
    // value. Whether it wrote the cast.
    bool cIntegerToEnumeration(Expr* value, Type* target)
    {
      EnumDecl* to = cEnumerationOf(target);
      if (!to || cValueOfEnumeration(value, to) || cArithmeticOf(value) != CArithmetic::Integer)
        return false;
      cWriteCast(value, cEnumerationSpelling(cWithoutQualifiers(target), to, toks[cFirstToken(value)].offset),
                 "integers given to an enumeration converted, as C converts them (C)");
      return true;
    }
    // Whether a C expression is a value of the enumeration to as kpp types it: one of its enumerators (whose type C
    // makes int), a value of its type, or a conditional choosing between two of them (zlib's `last ? finish_started :
    // need_more`).
    bool cValueOfEnumeration(Expr* value, EnumDecl* to)
    {
      Expr* bare = value;
      while (bare && bare->kind == NodeKind::ParenExpr)
        bare = static_cast<ParenExpr*>(bare)->inner;
      if (!bare)
        return false;
      if (bare->kind == NodeKind::NameExpr && static_cast<NameExpr*>(bare)->resolved &&
          static_cast<NameExpr*>(bare)->resolved->kind == NodeKind::EnumeratorDecl)
      {
        Decl* enumerator = static_cast<NameExpr*>(bare)->resolved;
        return std::find(to->enumerators.begin(), to->enumerators.end(), enumerator) != to->enumerators.end();
      }
      if (const EnumDecl* system = cSystemEnumeration(bare))
        return system == to;
      if (bare->kind == NodeKind::ConditionalExpr)
      {
        auto* c = static_cast<ConditionalExpr*>(bare);
        return c->then && cValueOfEnumeration(c->then, to) && cValueOfEnumeration(c->else_, to);
      }
      return cEnumerationOf(cTypeOf(bare)) == to;
    }
    // An integer type's name as exactIntegerName gives it, a signed or unsigned char's too (SDL's `typedef uint8_t Uint8`
    // is one, `typedef unsigned char` another): int8_t and uint8_t.
    std::string cIntegerName(Type* t)
    {
      std::string name = exactIntegerName(t);
      Type* bare = name.empty() ? cBare(t) : nullptr;
      if (bare && bare->kind == NodeKind::BuiltinType && static_cast<BuiltinType*>(bare)->keyword == Kw::char_)
      {
        auto* b = static_cast<BuiltinType*>(bare);
        if (b->isUnsigned || b->isSigned)
          return b->isUnsigned ? "uint8_t" : "int8_t";
      }
      return name;
    }
    // Whether a C integer value converts to the integer type target by narrowing ([dcl.init.list] 7: to a type that
    // cannot hold every value of the value's), which kpp's brace initialization, as C++'s, refuses for a value that is
    // no constant: SDL_mixer's `const char key[4] = { buffer[0], ... }` of a Uint8 buffer, its Ogg Vorbis decoder's
    // `{ format, vi->channels, vi->rate }` of a long rate for an int freq. C's long counts as 64 bits in the value and
    // as 32 in the target, so that a cast one platform's long asks for is written on every platform (the platforms'
    // merge makes one text of them; on the others it converts nothing). An operator's value has the type C gives it
    // (cIntegerTypeOfValue): SDL_hidapi_gip.c's `Uint8 buffer[] = { ..., header->flags & GIP_FLAG_SYSTEM, ...,
    // fragment_offset >> 24, ..., bytes_remaining >> 8 }`, an unsigned int, a Uint32 and an int; one whose operand's type
    // is not known is an int at least (C's integer promotions), which narrows to a smaller type. A literal or another
    // constant (cConstantInteger) narrows where the target does not hold its value, which kpp's brace initialization
    // refuses as C++'s does: OpenSSL's asn1_encode_test.c's `{ 0xff, -1, 1 }` of a struct of uint32_t members, whose -1
    // C converts to 4294967295. Its value is C's (cConstantValue); one this does not compute is left as it is.
    bool cIntegerNarrows(Expr* value, Type* target)
    {
      if (cIntegerLiteral(value) || cConstantInteger(value))
      {
        std::string to = cIntegerName(target);
        std::optional<CConstant> constant = to.empty() ? std::nullopt : cConstantValue(value);
        return constant && !cConstantHolds(to, *constant);
      }
      std::string from = cIntegerTypeOfValue(value), to = cIntegerName(target);
      if (to.empty() || from == to)
        return false;
      if (from.empty())
      {
        Type* type = cBare(cTypeOf(value));
        return cIntegerOperation(value) && cIntegerBits(to, true) < 32 && !(type && type->kind == NodeKind::PointerType);
      }
      int fromBits = cIntegerBits(from, false), toBits = cIntegerBits(to, true);
      if (fromBits <= 0 || toBits <= 0)
        return false;
      if (cIntegerSigned(from) == cIntegerSigned(to))
        return toBits < fromBits;
      return cIntegerSigned(from) || toBits <= fromBits; // (a signed value's negatives, or one bit more for an unsigned one)
    }
    // The bits of an integer type cIntegerName names, C's long's counting as 64 in a value and 32 in a target (as
    // cIntegerNarrows reads them), and whether it is signed.
    static int cIntegerBits(const std::string& name, bool ofTarget)
    {
      if (name == "long" || name == "unsigned long")
        return ofTarget ? 32 : 64;
      if (name == "char")
        return 8;
      return name == "size_t" ? 64 : atoi(name.c_str() + (name[0] == 'u' ? 4 : 3));
    }
    static bool cIntegerSigned(const std::string& name)
    {
      return name == "char" || name == "long" || name.compare(0, 3, "int") == 0;
    }
    // An integer type after C's integer promotions: one smaller than an int is an int.
    static std::string cPromotedInteger(const std::string& name)
    {
      return name.empty() || cIntegerBits(name, false) >= 32 ? name : std::string("int32_t");
    }
    // The type C's usual arithmetic conversions give two promoted integer types: the wider, or of one width the unsigned.
    static std::string cUsualIntegers(const std::string& a, const std::string& b)
    {
      if (a.empty() || b.empty() || a == b)
        return a.empty() || b.empty() ? std::string() : a;
      int aBits = cIntegerBits(a, false), bBits = cIntegerBits(b, false);
      if (cIntegerSigned(a) == cIntegerSigned(b))
        return aBits >= bBits ? a : b;
      const std::string& u = cIntegerSigned(a) ? b : a;
      const std::string& s = cIntegerSigned(a) ? a : b;
      return cIntegerBits(u, false) >= cIntegerBits(s, false) ? u : s;
    }
    // The type of a C integer constant's text, a literal's by its suffix and value (one beyond an int's range is a long
    // long, a hexadecimal or octal one an unsigned int where it fits one), a macro's of several literals and operators
    // theirs after the usual arithmetic conversions (`(1u << 5)` an unsigned int). Empty for a text with a name in it.
    static std::string cIntegerTextType(std::string_view text)
    {
      std::string type;
      for (size_t i = 0; i < text.size();)
      {
        char c = text[i];
        if (c == '\'')
          return {}; // (a character's literal, which the parse's literals type)
        if (isalpha((unsigned char)c) || c == '_')
          return {};
        if (!isdigit((unsigned char)c))
        {
          ++i;
          continue;
        }
        size_t end = i;
        while (end < text.size() && (isalnum((unsigned char)text[end]) || text[end] == '\''))
          ++end;
        std::string number(text.substr(i, end - i));
        number.erase(std::remove(number.begin(), number.end(), '\''), number.end());
        bool isUnsigned = false;
        int longs = 0;
        while (!number.empty() && strchr("uUlL", number.back()))
        {
          if (number.back() == 'u' || number.back() == 'U')
            isUnsigned = true;
          else
            ++longs;
          number.pop_back();
        }
        if (number.find_first_of(".eEpP") != std::string::npos && !(number.size() > 1 && (number[1] == 'x' || number[1] == 'X')))
          return {}; // (a floating literal)
        unsigned long long v = strtoull(number.c_str(), nullptr, 0);
        bool decimal = number.size() < 2 || number[0] != '0';
        std::string literal = longs >= 2 ? (isUnsigned || (!decimal && v > INT64_MAX) ? "uint64_t" : "int64_t")
                              : longs == 1 ? (isUnsigned ? "unsigned long" : "long")
                              : isUnsigned ? (v <= UINT32_MAX ? "uint32_t" : "uint64_t")
                              : v <= INT32_MAX ? "int32_t"
                              : !decimal && v <= UINT32_MAX ? "uint32_t"
                                                            : "int64_t";
        type = type.empty() ? literal : cUsualIntegers(type, literal);
        i = end;
      }
      return type;
    }
    // The C type of an integer value as cIntegerName names one, an operator's as C makes it: a shift's its promoted left
    // operand's, a unary minus's or complement's its promoted operand's, an arithmetic or bitwise operator's its promoted
    // operands' after the usual arithmetic conversions, a literal's or a macro constant's by its text (cIntegerTextType).
    // Empty when it is not known.
    std::string cIntegerTypeOfValue(Expr* value)
    {
      Expr* bare = value;
      while (bare && bare->kind == NodeKind::ParenExpr)
        bare = static_cast<ParenExpr*>(bare)->inner;
      if (!bare)
        return {};
      if (bare->kind == NodeKind::LiteralExpr)
      {
        TokenKind kind = static_cast<LiteralExpr*>(bare)->literalKind;
        if (kind == TokenKind::Char)
          return "int32_t";
        return kind == TokenKind::Number && bare->token < toks.size() ? cIntegerTextType(spelling(bare->token)) : std::string();
      }
      if (bare->kind == NodeKind::NameExpr)
      {
        auto* name = static_cast<NameExpr*>(bare);
        uint32_t symbol = name->name.parts.size() == 1 ? name->name.parts[0].symbol : UINT32_MAX;
        if (!name->resolved && bare->token < toks.size() && symbol != UINT32_MAX)
        {
          std::optional<std::string> text = cMacroTextAt(std::string(symbols.name(symbol)), toks[bare->token].offset);
          return text ? cIntegerTextType(*text) : std::string();
        }
      }
      if (bare->kind == NodeKind::UnaryExpr)
      {
        auto* u = static_cast<UnaryExpr*>(bare);
        if (!u->isKeyword && !u->postfix && (P(u->op) == P::Minus || P(u->op) == P::Plus || P(u->op) == P::Tilde))
          return cPromotedInteger(cIntegerTypeOfValue(u->operand));
      }
      if (bare->kind == NodeKind::BinaryExpr && !static_cast<BinaryExpr*>(bare)->isKeyword)
      {
        auto* b = static_cast<BinaryExpr*>(bare);
        if (P(b->op) == P::Shl || P(b->op) == P::Shr)
          return cPromotedInteger(cIntegerTypeOfValue(b->lhs));
        if (cIntegerOperation(b))
          return cUsualIntegers(cPromotedInteger(cIntegerTypeOfValue(b->lhs)), cPromotedInteger(cIntegerTypeOfValue(b->rhs)));
      }
      return cIntegerName(cTypeOf(bare));
    }
    // Whether a C value is an integer operator's: an arithmetic, bitwise or shift operator's, a unary minus's or
    // complement's (not a comparison's or a logical one's, which kpp makes a bool).
    static bool cIntegerOperation(Expr* value)
    {
      while (value && value->kind == NodeKind::ParenExpr)
        value = static_cast<ParenExpr*>(value)->inner;
      if (value && value->kind == NodeKind::UnaryExpr)
      {
        auto* u = static_cast<UnaryExpr*>(value);
        return !u->isKeyword && !u->postfix && (P(u->op) == P::Minus || P(u->op) == P::Tilde);
      }
      if (!value || value->kind != NodeKind::BinaryExpr || static_cast<BinaryExpr*>(value)->isKeyword)
        return false;
      static const std::set<P> operators = {P::Amp,   P::Pipe,  P::Caret,   P::Plus, P::Minus,
                                            P::Star,  P::Slash, P::Percent, P::Shl,  P::Shr};
      return operators.count(P(static_cast<BinaryExpr*>(value)->op)) > 0;
    }
    // Whether a C value is an integer constant expression kpp reads as one: literals, enumerators and macro constants of
    // literals (cIntegerTextType) under operators, sizeof, and conditionals of them (not a cast, which kpp's checker
    // does not read through).
    bool cConstantInteger(Expr* value)
    {
      while (value && value->kind == NodeKind::ParenExpr)
        value = static_cast<ParenExpr*>(value)->inner;
      if (!value)
        return false;
      switch (value->kind)
      {
        case NodeKind::LiteralExpr:
          return static_cast<LiteralExpr*>(value)->literalKind == TokenKind::Number ||
                 static_cast<LiteralExpr*>(value)->literalKind == TokenKind::Char;
        case NodeKind::SizeofExpr: return true;
        case NodeKind::NameExpr:
        {
          auto* name = static_cast<NameExpr*>(value);
          if (name->resolved)
            return name->resolved->kind == NodeKind::EnumeratorDecl;
          return !cIntegerTypeOfValue(value).empty();
        }
        case NodeKind::UnaryExpr:
          return !static_cast<UnaryExpr*>(value)->isKeyword && !static_cast<UnaryExpr*>(value)->postfix &&
                 (P(static_cast<UnaryExpr*>(value)->op) == P::Minus || P(static_cast<UnaryExpr*>(value)->op) == P::Plus ||
                  P(static_cast<UnaryExpr*>(value)->op) == P::Tilde || P(static_cast<UnaryExpr*>(value)->op) == P::Bang) &&
                 cConstantInteger(static_cast<UnaryExpr*>(value)->operand);
        case NodeKind::BinaryExpr:
        {
          auto* b = static_cast<BinaryExpr*>(value);
          static const std::set<P> assignments = {P::Assign,        P::PlusAssign, P::MinusAssign, P::StarAssign,
                                                  P::SlashAssign,   P::Comma,      P::AmpAssign,   P::PipeAssign,
                                                  P::PercentAssign, P::ShlAssign,  P::ShrAssign,   P::CaretAssign};
          return !b->isKeyword && !assignments.count(P(b->op)) && cConstantInteger(b->lhs) && cConstantInteger(b->rhs);
        }
        case NodeKind::ConditionalExpr:
        {
          auto* c = static_cast<ConditionalExpr*>(value);
          return c->then && cConstantInteger(c->cond) && cConstantInteger(c->then) && cConstantInteger(c->else_);
        }
        default:
          return false;
      }
    }
    // A C integer constant's value as C computes it: its bits in its type's (a type cIntegerName names), a signed
    // type's sign-extended to 64, as two's complement has them.
    struct CConstant
    {
      uint64_t bits = 0;
      std::string type;
    };
    // A value converted to an integer type as C converts it: the type's low bits of it, a signed type's sign-extended.
    static CConstant cConstantAs(uint64_t bits, const std::string& type)
    {
      int width = cIntegerBits(type, false);
      if (width > 0 && width < 64)
      {
        uint64_t mask = (uint64_t(1) << width) - 1;
        bits &= mask;
        if (cIntegerSigned(type) && (bits >> (width - 1)) & 1)
          bits |= ~mask;
      }
      return {bits, type};
    }
    // Whether the integer type `to` holds a constant's value. C's long counts as 64 bits here, as in a value: a constant
    // is cast where no platform's type holds it, so that the platforms' texts are one, and one that only Windows' 32-bit
    // long does not hold stays as it is (BN_ULONG's tables of 64-bit words, an unsigned long on Linux, are no casts).
    static bool cConstantHolds(const std::string& to, const CConstant& c)
    {
      int width = cIntegerBits(to, false);
      if (width <= 0 || width > 64)
        return true;
      if (cIntegerSigned(c.type) && int64_t(c.bits) < 0)
        return cIntegerSigned(to) && (width == 64 || int64_t(c.bits) >= -(int64_t(1) << (width - 1)));
      uint64_t largest = cIntegerSigned(to) ? (uint64_t(1) << (width - 1)) - 1 : width == 64 ? UINT64_MAX : (uint64_t(1) << width) - 1;
      return c.bits <= largest;
    }
    // C's unary minus, plus or complement of a constant, of its promoted type.
    static std::optional<CConstant> cConstantUnary(P op, const CConstant& c)
    {
      std::string type = cPromotedInteger(c.type);
      if (op == P::Minus)
        return cConstantAs(uint64_t(0) - c.bits, type);
      if (op == P::Tilde)
        return cConstantAs(~c.bits, type);
      if (op == P::Plus)
        return cConstantAs(c.bits, type);
      return std::nullopt;
    }
    // C's arithmetic, bitwise or shift operator of two constants: a shift of its promoted left operand's type, the others
    // of their promoted types after the usual arithmetic conversions. Nothing for a division by 0 or a signed division's
    // overflow, a shift by a negative count or by the bits of its type or more, or another operator.
    static std::optional<CConstant> cConstantBinary(P op, const CConstant& l, const CConstant& r)
    {
      if (op == P::Shl || op == P::Shr)
      {
        std::string type = cPromotedInteger(l.type);
        int width = cIntegerBits(type, false);
        if (width <= 0 || (cIntegerSigned(r.type) && int64_t(r.bits) < 0) || r.bits >= uint64_t(width))
          return std::nullopt;
        uint64_t bits = cConstantAs(l.bits, type).bits;
        bits = op == P::Shl ? bits << r.bits : cIntegerSigned(type) ? uint64_t(int64_t(bits) >> r.bits) : bits >> r.bits;
        return cConstantAs(bits, type);
      }
      std::string type = cUsualIntegers(cPromotedInteger(l.type), cPromotedInteger(r.type));
      if (type.empty())
        return std::nullopt;
      uint64_t a = cConstantAs(l.bits, type).bits, b = cConstantAs(r.bits, type).bits;
      bool isSigned = cIntegerSigned(type);
      switch (op)
      {
        case P::Plus: return cConstantAs(a + b, type);
        case P::Minus: return cConstantAs(a - b, type);
        case P::Star: return cConstantAs(a * b, type);
        case P::Amp: return cConstantAs(a & b, type);
        case P::Pipe: return cConstantAs(a | b, type);
        case P::Caret: return cConstantAs(a ^ b, type);
        case P::Slash:
        case P::Percent:
          if (b == 0 || (isSigned && int64_t(a) == INT64_MIN && int64_t(b) == -1))
            return std::nullopt;
          if (isSigned)
            return cConstantAs(uint64_t(op == P::Slash ? int64_t(a) / int64_t(b) : int64_t(a) % int64_t(b)), type);
          return cConstantAs(op == P::Slash ? a / b : a % b, type);
        default: return std::nullopt;
      }
    }
    // The value of a C integer literal's text, of its type (cIntegerTextType): `0xff`, `1u`, `0x7fffffffL`. Nothing for
    // a floating literal or one that no type holds.
    static std::optional<CConstant> cLiteralConstant(std::string_view text)
    {
      std::string number(text);
      number.erase(std::remove(number.begin(), number.end(), '\''), number.end());
      std::string type = cIntegerTextType(number);
      while (!number.empty() && strchr("uUlL", number.back()))
        number.pop_back();
      if (type.empty() || number.empty() || !isdigit((unsigned char)number[0]))
        return std::nullopt;
      errno = 0;
      char* end = nullptr;
      unsigned long long value = strtoull(number.c_str(), &end, 0);
      if (errno == ERANGE || !end || *end)
        return std::nullopt;
      return cConstantAs(value, type);
    }
    // The value of a C macro constant's text, its macros written out (cMacroTextAt): integer literals under parentheses
    // and C's unary and binary arithmetic, bitwise and shift operators, `#define ALL_ONES (-1)`, `#define TOP_BIT (1u <<
    // 31)`, as cConstantValue computes the parse's. Nothing for a text with anything else in it: a name, a character, a
    // cast, a comparison.
    static std::optional<CConstant> cTextConstant(std::string_view text)
    {
      size_t at = 0;
      std::optional<CConstant> c = cTextConstantFrom(text, at, 0, 0);
      while (at < text.size() && isspace((unsigned char)text[at]))
        ++at;
      return at == text.size() ? c : std::nullopt;
    }
    // (cTextConstant's operand at `at`, and the binary operators after it that bind tighter than `above`.)
    static std::optional<CConstant> cTextConstantFrom(std::string_view text, size_t& at, int above, int depth)
    {
      auto blanks = [&] {
        while (at < text.size() && isspace((unsigned char)text[at]))
          ++at;
      };
      blanks();
      if (at >= text.size() || depth > 64)
        return std::nullopt;
      std::optional<CConstant> left;
      char c = text[at];
      if (c == '(')
      {
        ++at;
        left = cTextConstantFrom(text, at, 0, depth + 1);
        blanks();
        if (!left || at >= text.size() || text[at] != ')')
          return std::nullopt;
        ++at;
      }
      else if (c == '-' || c == '+' || c == '~')
      {
        ++at;
        std::optional<CConstant> operand = cTextConstantFrom(text, at, 11, depth + 1); // (binds tighter than any binary)
        left = operand ? cConstantUnary(c == '-' ? P::Minus : c == '+' ? P::Plus : P::Tilde, *operand) : std::nullopt;
      }
      else if (isdigit((unsigned char)c))
      {
        size_t end = at;
        while (end < text.size() && (isalnum((unsigned char)text[end]) || text[end] == '\'' || text[end] == '.'))
          ++end;
        left = cLiteralConstant(text.substr(at, end - at));
        at = end;
      }
      struct Binary
      {
        std::string_view spelling;
        P op;
        int precedence;
      };
      static const Binary binaries[] = {{"<<", P::Shl, 8},  {">>", P::Shr, 8},   {"*", P::Star, 10}, {"/", P::Slash, 10},
                                        {"%", P::Percent, 10}, {"+", P::Plus, 9}, {"-", P::Minus, 9}, {"&", P::Amp, 5},
                                        {"^", P::Caret, 4}, {"|", P::Pipe, 3}};
      while (left)
      {
        blanks();
        const Binary* found = nullptr;
        for (const Binary& b : binaries)
          if (text.substr(at, b.spelling.size()) == b.spelling)
          {
            found = &b;
            break;
          }
        if (!found || found->precedence <= above)
          break;
        at += found->spelling.size();
        std::optional<CConstant> right = cTextConstantFrom(text, at, found->precedence, depth + 1);
        left = right ? cConstantBinary(found->op, *left, *right) : std::nullopt;
      }
      return left;
    }
    // A C integer constant's value as C computes it: a literal's, of its text's type (cLiteralConstant), a macro
    // constant's of its text (cTextConstant), a unary or binary operator's (cConstantUnary, cConstantBinary) of
    // constants. Nothing for the others: a character, sizeof, an enumerator, a conditional, a cast.
    std::optional<CConstant> cConstantValue(Expr* value, int depth = 0)
    {
      while (value && value->kind == NodeKind::ParenExpr)
        value = static_cast<ParenExpr*>(value)->inner;
      if (!value || depth > 64)
        return std::nullopt;
      if (value->kind == NodeKind::LiteralExpr)
        return static_cast<LiteralExpr*>(value)->literalKind == TokenKind::Number && value->token < toks.size()
                 ? cLiteralConstant(spelling(value->token))
                 : std::nullopt;
      if (value->kind == NodeKind::NameExpr)
      {
        auto* name = static_cast<NameExpr*>(value);
        uint32_t symbol = name->name.parts.size() == 1 ? name->name.parts[0].symbol : UINT32_MAX;
        if (name->resolved || value->token >= toks.size() || symbol == UINT32_MAX)
          return std::nullopt;
        std::optional<std::string> text = cMacroTextAt(std::string(symbols.name(symbol)), toks[value->token].offset);
        return text ? cTextConstant(*text) : std::nullopt;
      }
      if (value->kind == NodeKind::UnaryExpr)
      {
        auto* u = static_cast<UnaryExpr*>(value);
        std::optional<CConstant> operand = u->isKeyword || u->postfix ? std::nullopt : cConstantValue(u->operand, depth + 1);
        return operand ? cConstantUnary(P(u->op), *operand) : std::nullopt;
      }
      if (value->kind == NodeKind::BinaryExpr && !static_cast<BinaryExpr*>(value)->isKeyword)
      {
        auto* b = static_cast<BinaryExpr*>(value);
        std::optional<CConstant> l = cConstantValue(b->lhs, depth + 1);
        std::optional<CConstant> r = l ? cConstantValue(b->rhs, depth + 1) : std::nullopt;
        return r ? cConstantBinary(P(b->op), *l, *r) : std::nullopt;
      }
      return std::nullopt;
    }
    // The text of the C macro constant name in force at offset, its macros written out (a header's,
    // codec_internal.h's `#define PACKETBLOBS 15`, or the file's own), or nothing.
    std::optional<std::string> cMacroTextAt(const std::string& name, uint32_t offset)
    {
      if (const std::string* own = cWrittenOutMacros && cWrittenOutMacros->count("*") ? cOwnObjectAt(name, offset) : nullptr)
        return cExpandedObject(*own, offset);
      if (auto macro = objectMacros.find(name); macro != objectMacros.end() && macroHoldsAt(name, offset))
        return cExpandedObject(macro->second, offset);
      return std::nullopt;
    }
    // The type of a C macro constant's expansion that is a cast to a typedef's name, `((T) (x))`, `(T)(x)` or `(T)x`: the
    // type the library's typedef of the name is, or where it has none, a system header's (cSystemTypes); else null. C
    // types a macro's use by its expansion, which the parse does not read (it reads a name it does not know): SDL3's
    // kmsdrm driver gives SDL_egl.h's `#define EGL_NO_CONTEXT EGL_CAST(EGLContext,0)`, `((EGLContext) (0))` written out, to
    // an SDL_GLContext, a pointer to a struct, which C converts from the void* an EGLContext is, and kpp with a cast ("a
    // pointer (void*) does not convert to SDL_GLContextState* without a cast").
    Type* cMacroCastType(const std::string& text) const
    {
      // the text's tokens, roughly: names and numbers, literals, the other characters one each
      std::vector<std::string> t;
      for (size_t i = 0; i < text.size();)
      {
        size_t end = i + 1;
        if (isspace((unsigned char)text[i]))
        {
          ++i;
          continue;
        }
        if (text[i] == '"' || text[i] == '\'')
        {
          while (end < text.size() && text[end] != text[i])
            end += text[end] == '\\' ? 2 : 1;
          end = std::min(end + 1, text.size());
        }
        else if (isIdentChar(text[i]))
          while (end < text.size() && (isIdentChar(text[end]) || text[end] == '.'))
            ++end;
        t.push_back(text.substr(i, end - i));
        i = end;
      }
      // the parenthesis that closes the one at open, or npos
      auto closing = [&](size_t open) -> size_t
      {
        int depth = 0;
        for (size_t k = open; k < t.size(); ++k)
          if ((depth += t[k] == "(" ? 1 : t[k] == ")" ? -1 : 0) == 0)
            return k;
        return std::string::npos;
      };
      size_t begin = 0, end = t.size();
      while (end - begin >= 2 && t[begin] == "(" && closing(begin) == end - 1)
        ++begin, --end;
      // `( NAME )`, then one operand to the end: a parenthesised one or a single token (a name, a number, a literal)
      auto named = [](const std::string& token) { return isalpha((unsigned char)token[0]) || token[0] == '_'; };
      if (end - begin < 4 || t[begin] != "(" || !named(t[begin + 1]) || t[begin + 2] != ")")
        return nullptr;
      size_t operand = begin + 3;
      bool single = operand + 1 == end && (isIdentChar(t[operand][0]) || t[operand][0] == '\'' || t[operand][0] == '"');
      if (t[operand] == "(" ? closing(operand) != end - 1 : !single)
        return nullptr;
      const std::string& name = t[begin + 1];
      if (cLibraryTypedefs)
        if (auto found = cLibraryTypedefs->find(name); found != cLibraryTypedefs->end())
        {
          Type* type = nullptr;
          for (Decl* d : found->second)
          {
            Type* each = static_cast<VariableDecl*>(d)->type;
            if (!each || (type && cSpelling(type) != cSpelling(each)))
              return nullptr;
            type = each;
          }
          return type;
        }
      if (cSystemTypes)
        if (auto found = cSystemTypes->find(name);
            found != cSystemTypes->end() && found->second->kind == NodeKind::VariableDecl && (found->second->flags & DF_Typedef))
          return static_cast<VariableDecl*>(found->second)->type;
      return nullptr;
    }
    // An integer division whose value goes to a floating target (bitrate.c's `bm->avgfloat=PACKETBLOBS/2;`,
    // 15/2 into a double): C converts the truncated quotient, which kpp asks the code to say it means
    // (`double(a / b)`), so the conversion is written, `(double)(15/2)`. Not a division of constants that
    // divide exactly, which truncates nothing (`3600/2`). Whether it wrote the cast.
    bool cIntegerDivisionToFloating(Expr* value, Type* target)
    {
      CArithmetic to = cArithmeticOfType(target);
      if (to != CArithmetic::Float && to != CArithmetic::Double)
        return false;
      Expr* bare = value;
      while (bare->kind == NodeKind::ParenExpr)
        bare = static_cast<ParenExpr*>(bare)->inner;
      if (bare->kind != NodeKind::BinaryExpr || static_cast<BinaryExpr*>(bare)->isKeyword || P(static_cast<BinaryExpr*>(bare)->op) != P::Slash)
        return false;
      auto* division = static_cast<BinaryExpr*>(bare);
      std::optional<long long> dividend, divisor;
      if (cOperandArithmetic(division->lhs, &dividend) != CArithmetic::Integer || cOperandArithmetic(division->rhs, &divisor) != CArithmetic::Integer)
        return false;
      if (dividend && divisor && *divisor != 0 && *dividend % *divisor == 0)
        return false;
      cWriteCast(value, cSpelling(target), "integer divisions converted to a floating type, as C converts them (C)");
      return true;
    }
    // The data members a braced initializer of the struct or union c gives values to in order (a union's
    // first), their types (and the members themselves, in members if given), or false where this does not follow it (an
    // anonymous struct or union among them).
    bool cInitializedMembers(ClassDecl* c, std::vector<Type*>& out, std::vector<VariableDecl*>* members = nullptr) const
    {
      for (Decl* m : c->members)
      {
        if (m->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(m)->name.empty())
          return false; // (C11's anonymous member, or the unnamed type of a declarator)
        if (m->kind != NodeKind::VariableDecl || (m->flags & (DF_Static | DF_Typedef)) || static_cast<VariableDecl*>(m)->name.empty())
          continue; // (a type defined in it, an unnamed bit-field: no value)
        out.push_back(static_cast<VariableDecl*>(m)->type);
        if (members)
          members->push_back(static_cast<VariableDecl*>(m));
        if (c->keyword == Kw::union_)
          break;
      }
      return true;
    }
    // The struct or union t names: this file's own of the name, where the parse took another file's (cOwnStructFor), as
    // OpenSSL's asn1_encode_test.c and asn1_decode_test.c each define `typedef struct { ... } ASN1_UINT32_DATA;` (a
    // struct that takes the typedef's name), the first's of three members and the second's of one, and the parse took the
    // second's for the first's braces, `{ 0xff, -1, 1 }`, whose -1 for a uint32_t member got no cast.
    ClassDecl* cClassOf(Type* t) const
    {
      if (!t || t->kind != NodeKind::NamedType || !static_cast<NamedType*>(t)->resolved || static_cast<NamedType*>(t)->resolved->kind != NodeKind::ClassDecl)
        return nullptr;
      auto* c = static_cast<ClassDecl*>(static_cast<NamedType*>(t)->resolved);
      ClassDecl* own = cOwnStructFor(c);
      return own ? own : c;
    }
    // A value of braces of an arithmetic type, which kpp's brace initialization refuses where it narrows: a floating
    // value for an integer, an integer that the type does not hold, cast as C converts them. Whether it wrote the cast.
    bool cBracedArithmetic(Expr* value, Type* type)
    {
      CArithmetic from = cArithmeticOf(value);
      if (cArithmeticOfType(type) == CArithmetic::Integer && (from == CArithmetic::Float || from == CArithmetic::Double))
        cWriteCast(value, cSpelling(type), "floating values in an integer's braces converted, as C converts them (C)");
      else if (cIntegerNarrows(value, type))
        cWriteCast(value, cSpelling(cWithoutQualifiers(type)), "integers narrowed in braces converted, as C converts them (C)");
      else
        return false;
      return true;
    }
    // Whether a macro's text is one pair of braces, `{ NULL, 0, NULL, 0, 0 }`.
    static bool cBracesText(const std::string& text)
    {
      size_t first = text.find_first_not_of(" \t\r\n"), last = text.find_last_not_of(" \t\r\n");
      if (first == std::string::npos || text[first] != '{' || text[last] != '}')
        return false;
      int nesting = 0;
      for (size_t k = first; k <= last; ++k)
      {
        char d = text[k];
        if (size_t end = commentEnd(text, k); end != std::string::npos && end <= last)
        {
          k = end - 1; // (a comment: no braces, no literals)
          continue;
        }
        if (d == '"' || d == '\'')
        {
          for (++k; k < last && text[k] != d; ++k)
            if (text[k] == '\\')
              ++k;
          continue;
        }
        if (d == '(' || d == '[' || d == '{')
          ++nesting;
        else if ((d == ')' || d == ']' || d == '}') && --nesting == 0 && k != last)
          return false;
      }
      return nesting == 0;
    }
    // A value of the braces of a struct c that is a macro's use whose expansion is braces of its own, c's: params.h's
    // `OSSL_PARAM_utf8_string(key, addr, sz)`, whose body is OSSL_PARAM_DEFN's `{ (key), (type), (addr), (sz),
    // OSSL_PARAM_UNMODIFIED }`, and the object-like OSSL_PARAM_END, `{ NULL, 0, NULL, 0, 0 }`. The arguments that are
    // its members' values are converted to their types, as its own braces' values are (cMacroParameterTargets):
    // kmac_prov.c's `OSSL_PARAM_utf8_string("digest", OSSL_DIGEST_NAME_KECCAK_KMAC128, sizeof(...))` gives a string to
    // the `void *data`, which kpp casts. Whether it is one: the values after it are the next members'.
    bool cMacroBracesValue(Expr* value, ClassDecl* c)
    {
      Expr* callee = value->kind == NodeKind::CallExpr ? static_cast<CallExpr*>(value)->callee : value;
      if (callee->kind != NodeKind::NameExpr || callee->token >= toks.size())
        return false;
      auto* name = static_cast<NameExpr*>(callee);
      if (name->resolved || name->name.global || name->name.parts.size() != 1 || name->name.parts[0].symbol == UINT32_MAX)
        return false;
      std::string written(symbols.name(name->name.parts[0].symbol));
      uint32_t offset = toks[callee->token].offset;
      if (value->kind != NodeKind::CallExpr)
      {
        std::optional<std::string> text = cMacroTextAt(written, offset);
        return text && cBracesText(*text);
      }
      const LocalMacro* lm = localMacroAt(written, offset);
      if (!lm)
        return false;
      bool braces = false;
      std::map<size_t, Type*> targets = cMacroParameterTargets(*lm, offset, 0, c, &braces);
      if (!braces)
        return false;
      auto* call = static_cast<CallExpr*>(value);
      for (const auto& [index, type] : targets)
        if (index < call->args.size() && !cBracedArithmetic(call->args[index], type))
          cConvert(call->args[index], type);
      return true;
    }
    // A braced initializer of an object of type target: C converts each value to its member's or element's
    // type as on assignment, and kpp's brace initialization, as C++'s, refuses one that narrows
    // ([dcl.init.list] 7), a floating value for an integer, which gets the cast that says it is meant
    // (vorbis's psych_44.h's `{99.}` of an `int coupling_pkHz[PACKETBLOBS]`: `(int)99.`). Followed while each
    // aggregate has braces of its own: C's brace elision (values that run on into an aggregate's members),
    // designators and the types this does not know are not, and kpp's error stays for what is there.
    void cBracedInitializer(BraceInitExpr* braces, Type* target)
    {
      if (!braces->designators.empty())
        return;
      Type* t = cBare(target);
      if (!t)
        return;
      std::vector<Type*> types;
      std::vector<VariableDecl*> members; // (a struct's or union's)
      if (t->kind == NodeKind::ArrayType)
        types.assign(braces->args.size(), static_cast<ArrayType*>(t)->element);
      else if (ClassDecl* c = cClassOf(t))
      {
        if (!cInitializedMembers(c, types, &members))
          return;
      }
      else
        types.assign(1, target); // (a scalar's braces: `int x = {99.}`)
      for (size_t a = 0; a < braces->args.size() && a < types.size(); ++a)
      {
        Expr* value = braces->args[a];
        if (value->kind == NodeKind::BraceInitExpr)
        {
          cBracedInitializer(static_cast<BraceInitExpr*>(value), types[a]);
          continue;
        }
        Type* member = cBare(types[a]);
        if (ClassDecl* c = member ? cClassOf(member) : nullptr; c && cMacroBracesValue(value, c))
          continue;
        if (!member || member->kind == NodeKind::ArrayType || cClassOf(member))
          return; // (brace elision, or a string for a char array: not followed)
        if (cBracedArithmetic(value, types[a]))
          continue;
        if (std::string aggregate = a < members.size() && !cDriverFunctionForTheCore(value, members[a]).empty() ? cSpelling(t) : "";
            !aggregate.empty())
        {
          // (a function of a driver's struct for the core's pointer, cDriverFunctionForTheCore: cast to the member's type,
          // which has no spelling of cSpelling's, `(decltype(((ossl_record_method_st*)nullptr)->free))tls_free`)
          std::string name(symbols.name(members[a]->name.last().symbol));
          name += lookupKeyword(name) != UINT32_MAX ? "_" : ""; // (renamed as the C names are)
          cWriteCast(value, "decltype(((" + aggregate + "*)nullptr)->" + name + ")",
                     "functions of a driver's struct given to the core's pointers to functions, cast (C)", true);
        }
        else
          cConvert(value, types[a]);
      }
    }
    // The typed pointer parameters of the C library's functions that C code passes a void* (the
    // converter does not read the C library's headers): by function, by argument index.
    static const std::map<int, std::string>* cLibraryPointerParameters(std::string_view function)
    {
      static const std::map<std::string_view, std::map<int, std::string>> table = {
        {"_wopen", {{0, "const wchar_t*"}}},   // zlib's gz_open(const void* path, ...)
        {"wcstombs", {{1, "const wchar_t*"}}}, // and its length
        {"wcslen", {{0, "const wchar_t*"}}},   // minizip's iowin32.c (its filename is a void*)
        {"wcsncpy", {{0, "wchar_t*"}, {1, "const wchar_t*"}}},
        {"wcscpy", {{0, "wchar_t*"}, {1, "const wchar_t*"}}},
        {"wcscat", {{0, "wchar_t*"}, {1, "const wchar_t*"}}},
        {"strlen", {{0, "const char*"}}},
        {"strncpy", {{0, "char*"}, {1, "const char*"}}},
        {"strcpy", {{0, "char*"}, {1, "const char*"}}},
        {"strcat", {{0, "char*"}, {1, "const char*"}}},
        {"_tcslen", {{0, "const char*"}}}, // (the TCHAR names, narrow: tcharNames)
        {"_tcsncpy", {{0, "char*"}, {1, "const char*"}}},
        {"_tcscpy", {{0, "char*"}, {1, "const char*"}}},
        {"_tcscat", {{0, "char*"}, {1, "const char*"}}},
      };
      auto it = table.find(function);
      return it == table.end() ? nullptr : &it->second;
    }
    // A type's spelling with the C macros it names written out as their uses at offset are (convertTokens):
    // the type of mdct.c's `DATA_TYPE *T=_ogg_malloc(...)` is spelled DATA_TYPE, mdct.h's `#define DATA_TYPE
    // float`, which the declaration writes as float and kpp does not know.
    std::string cMacrosWrittenOut(const std::string& spelled, uint32_t offset)
    {
      std::string out;
      for (size_t k = 0; k < spelled.size();)
      {
        size_t e = k;
        while (e < spelled.size() && isIdentChar(spelled[e]))
          ++e;
        if (e == k || isdigit((unsigned char)spelled[k]))
        {
          out += e == k ? spelled.substr(k++, 1) : spelled.substr(k, e - k);
          k = std::max(k, e);
          continue;
        }
        std::string word = spelled.substr(k, e - k);
        bool qualified = (k >= 2 && spelled.compare(k - 2, 2, "::") == 0) || spelled.compare(e, 2, "::") == 0;
        k = e;
        if (!qualified && !cNamedConstant(word))
        {
          if (const std::string* own = cWrittenOutMacros && cWrittenOutMacros->count("*") ? cOwnObjectAt(word, offset) : nullptr)
          {
            out += rescanMacros(cExpandedObject(*own, offset), offset, word);
            continue;
          }
          if (auto macro = objectMacros.find(word); macro != objectMacros.end() && macroHoldsAt(word, offset))
          {
            out += rescanMacros(cExpandedObject(macro->second, offset), offset, word);
            continue;
          }
        }
        out += word;
      }
      return out;
    }
    // value, a void*, cast to the object pointer type spelled.
    void cCast(Expr* value, const std::string& typeSpelled) { cWriteCast(value, typeSpelled, "void* converted to object pointers with a cast (C)"); }
    // value cast to the type spelled, the macros it names written out (`(T)value`, or `(T)(value)` where the
    // cast would take less than all of it), counted as label. (written: the spelling is the conversion's text already)
    void cWriteCast(Expr* value, const std::string& typeSpelled, const char* label, bool written = false)
    {
      if (typeSpelled.empty())
        return;
      Expr* bare = value;
      while (bare->kind == NodeKind::ParenExpr)
        bare = static_cast<ParenExpr*>(bare)->inner;
      uint32_t first = cFirstToken(value);
      std::string spelled = written ? typeSpelled : cMacrosWrittenOut(typeSpelled, toks[first].offset);
      bool postfix = bare->kind == NodeKind::NameExpr || bare->kind == NodeKind::MemberExpr || bare->kind == NodeKind::CallExpr ||
                     bare->kind == NodeKind::IndexExpr || bare->kind == NodeKind::LiteralExpr || value->kind == NodeKind::ParenExpr;
      std::string cast = "(" + spelled + ")" + (postfix ? "" : "(");
      // (a value that starts with a local macro's use: before its expansion, which would cancel it)
      if (toks[first].getKind() == TokenKind::Identifier && first + 1 < toks.size() && toks[first + 1].is(P::LParen) &&
          localMacroAt(std::string(spelling(first)), toks[first].offset))
        cBeforeMacroUse[toks[first].offset] += cast;
      else
        cInsertOuter(toks[first].offset, cast);
      if (!postfix)
        insert(cExpressionEnd(first), ")");
      counts.add(label);
    }
    // The arithmetic type of a C expression, as far as a call of C's math functions needs it.
    enum class CArithmetic { Unknown, Integer, Float, Double };
    CArithmetic cArithmeticOfType(Type* t) const
    {
      t = cBare(t);
      if (!t)
        return CArithmetic::Unknown;
      if (t->kind == NodeKind::NamedType)
      {
        // (an enumeration, or a system header's integer type by its name: stdint.h's uint32_t, which SDL's Uint32 is)
        Decl* d = cNamedTypeDecl(static_cast<NamedType*>(t));
        return (d && d->kind == NodeKind::EnumDecl) || !exactIntegerName(t).empty() ? CArithmetic::Integer : CArithmetic::Unknown;
      }
      if (t->kind != NodeKind::BuiltinType)
        return CArithmetic::Unknown;
      switch (static_cast<BuiltinType*>(t)->keyword)
      {
        case Kw::float_: return CArithmetic::Float;
        case Kw::double_: return CArithmetic::Double; // long double too: a double in kpp
        case Kw::int_:
        case Kw::char_:
        case Kw::short_:
        case Kw::long_:
        case Kw::signed_:
        case Kw::unsigned_:
        case Kw::bool_:
        case Kw::wchar_t_: return CArithmetic::Integer;
        default: return CArithmetic::Unknown;
      }
    }
    // The type C's usual arithmetic conversions give two operands.
    static CArithmetic cUsualArithmetic(CArithmetic a, CArithmetic b)
    {
      if (a == CArithmetic::Double || b == CArithmetic::Double)
        return CArithmetic::Double;
      if (a == CArithmetic::Unknown || b == CArithmetic::Unknown)
        return CArithmetic::Unknown;
      return a == CArithmetic::Float || b == CArithmetic::Float ? CArithmetic::Float : CArithmetic::Integer;
    }
    CArithmetic cArithmeticOf(Expr* e)
    {
      if (!e)
        return CArithmetic::Unknown;
      switch (e->kind)
      {
        case NodeKind::ParenExpr: return cArithmeticOf(static_cast<ParenExpr*>(e)->inner);
        case NodeKind::LiteralExpr:
        {
          auto* literal = static_cast<LiteralExpr*>(e);
          if (literal->literalKind == TokenKind::Char)
            return CArithmetic::Integer;
          // (stdbool.h's true and false, 1 and 0: SDL3's `SDL_UpdateFullscreenMode(window, false, false)` of an
          // SDL_FullscreenOp, whose SDL_FULLSCREEN_OP_LEAVE is 0)
          if (literal->literalKind == TokenKind::Keyword && (literal->keyword == Kw::true_ || literal->keyword == Kw::false_))
            return CArithmetic::Integer;
          if (literal->literalKind != TokenKind::Number || e->token >= toks.size())
            return CArithmetic::Unknown;
          std::string_view s = spelling(e->token);
          bool hex = s.size() > 1 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X');
          bool floating = s.find('.') != std::string_view::npos || (hex ? s.find_first_of("pP") : s.find_first_of("eE")) != std::string_view::npos;
          if (!floating)
            return CArithmetic::Integer;
          return !hex && (s.back() == 'f' || s.back() == 'F') ? CArithmetic::Float : CArithmetic::Double;
        }
        case NodeKind::CallExpr:
        {
          Expr* callee = cCalled(static_cast<CallExpr*>(e)->callee);
          if (callee->kind == NodeKind::NameExpr && !static_cast<NameExpr*>(callee)->resolved &&
              static_cast<NameExpr*>(callee)->name.parts.size() == 1 && static_cast<NameExpr*>(callee)->name.parts[0].symbol != UINT32_MAX)
          {
            // C's math functions, which the converter does not read the headers of: a double, a float of the `f` ones
            std::string_view name = symbols.name(static_cast<NameExpr*>(callee)->name.parts[0].symbol);
            bool single = name.size() > 1 && name.back() == 'f' && cMathDoubleParameters(name.substr(0, name.size() - 1));
            if (single || cMathDoubleParameters(name))
              return cMathReturnsInteger(single ? name.substr(0, name.size() - 1) : name) ? CArithmetic::Integer
                     : single                                                            ? CArithmetic::Float
                                                                                         : CArithmetic::Double;
          }
          return cArithmeticOfType(cTypeOf(e));
        }
        case NodeKind::NameExpr:
        {
          auto* name = static_cast<NameExpr*>(e);
          if ((name->resolved && name->resolved->kind == NodeKind::EnumeratorDecl) || cSystemEnumeration(name))
            return CArithmetic::Integer;
          // (a C macro constant of an integer, the conversion's text of it: evp.h's `#define EVP_RAND_STATE_ERROR 2`,
          // which drbg.c gives its enum drbg_status_e state)
          if (!name->resolved && !name->name.global && name->name.parts.size() == 1 && name->name.parts[0].symbol != UINT32_MAX &&
              e->token < toks.size())
            if (std::optional<std::string> text = cMacroTextAt(std::string(symbols.name(name->name.parts[0].symbol)), toks[e->token].offset);
                text && cIntegerText(*text))
              return CArithmetic::Integer;
          return cArithmeticOfType(cTypeOf(e));
        }
        case NodeKind::MemberExpr:
        case NodeKind::IndexExpr:
        case NodeKind::CastExpr: return cArithmeticOfType(cTypeOf(e));
        case NodeKind::SizeofExpr: return CArithmetic::Integer;
        case NodeKind::UnaryExpr:
        {
          auto* u = static_cast<UnaryExpr*>(e);
          if (u->isKeyword)
            return CArithmetic::Unknown;
          switch (P(u->op))
          {
            case P::Minus:
            case P::Plus:
            case P::PlusPlus:
            case P::MinusMinus:
              return cArithmeticOf(u->operand); // (integer promotion keeps an integer an integer, a float a float)
            case P::Bang:
            case P::Tilde: return CArithmetic::Integer;
            case P::Star: return cArithmeticOfType(cTypeOf(e));
            default: return CArithmetic::Unknown;
          }
        }
        case NodeKind::BinaryExpr:
        {
          auto* b = static_cast<BinaryExpr*>(e);
          if (b->isKeyword)
            return CArithmetic::Unknown;
          switch (P(b->op))
          {
            case P::Plus:
            case P::Minus:
            case P::Star:
            case P::Slash: return cUsualArithmetic(cArithmeticOf(b->lhs), cArithmeticOf(b->rhs));
            case P::Assign:
            case P::PlusAssign:
            case P::MinusAssign:
            case P::StarAssign:
            case P::SlashAssign: return cArithmeticOf(b->lhs);
            case P::Comma: return cArithmeticOf(b->rhs);
            case P::Percent:
            case P::Shl:
            case P::Shr:
            case P::Amp:
            case P::Pipe:
            case P::Caret:
            case P::Less:
            case P::Greater:
            case P::LessEq:
            case P::GreaterEq:
            case P::EqEq:
            case P::NotEq:
            case P::AndAnd:
            case P::OrOr: return CArithmetic::Integer;
            default: return CArithmetic::Unknown;
          }
        }
        case NodeKind::ConditionalExpr:
        {
          auto* c = static_cast<ConditionalExpr*>(e);
          return c->then ? cUsualArithmetic(cArithmeticOf(c->then), cArithmeticOf(c->else_)) : CArithmetic::Unknown;
        }
        default: return CArithmetic::Unknown;
      }
    }
    // The arithmetic type of a C constant's text by its spelling, a number (signed, in parentheses) as a
    // literal's, and an integer's value (value); Unknown for any other text.
    static CArithmetic cArithmeticOfText(std::string_view s, std::optional<long long>* value = nullptr)
    {
      auto trim = [](std::string_view& v)
      {
        while (!v.empty() && isspace((unsigned char)v.front()))
          v.remove_prefix(1);
        while (!v.empty() && isspace((unsigned char)v.back()))
          v.remove_suffix(1);
      };
      trim(s);
      while (s.size() >= 2 && s.front() == '(' && s.back() == ')')
      {
        size_t close = 0;
        for (int depth = 0; close < s.size(); ++close)
          if (s[close] == '(')
            ++depth;
          else if (s[close] == ')' && --depth == 0)
            break;
        if (close + 1 != s.size())
          break; // (`(a)+(b)`: not one parenthesized whole)
        s = s.substr(1, s.size() - 2);
        trim(s);
      }
      bool negative = !s.empty() && s[0] == '-';
      if (!s.empty() && (s[0] == '-' || s[0] == '+'))
      {
        s.remove_prefix(1);
        trim(s);
      }
      if (s.empty() || !(isdigit((unsigned char)s[0]) || (s[0] == '.' && s.size() > 1 && isdigit((unsigned char)s[1]))))
        return CArithmetic::Unknown;
      bool hex = s.size() > 1 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X');
      for (size_t k = 0; k < s.size(); ++k)
        if (!(isalnum((unsigned char)s[k]) || s[k] == '.' ||
              ((s[k] == '+' || s[k] == '-') && k > 0 && (hex ? s[k - 1] == 'p' || s[k - 1] == 'P' : s[k - 1] == 'e' || s[k - 1] == 'E'))))
          return CArithmetic::Unknown;
      if (s.find('.') != std::string_view::npos || (hex ? s.find_first_of("pP") : s.find_first_of("eE")) != std::string_view::npos)
        return !hex && (s.back() == 'f' || s.back() == 'F') ? CArithmetic::Float : CArithmetic::Double;
      if (value)
      {
        unsigned long long v = strtoull(std::string(s).c_str(), nullptr, 0); // (wrapping, as cOperandArithmetic's)
        *value = (long long)(negative ? 0ULL - v : v);
      }
      return CArithmetic::Integer;
    }
    // The arithmetic type of an operand of a division, and its value where it is a known integer constant:
    // a number, a macro constant of one (the parse reads PACKETBLOBS as a name it does not know), or
    // arithmetic of them (`(PACKETBLOBS + 1) / 2`). The value wraps, as unsigned arithmetic: it only says
    // whether a division is exact.
    CArithmetic cOperandArithmetic(Expr* e, std::optional<long long>* value)
    {
      Expr* bare = e;
      while (bare && bare->kind == NodeKind::ParenExpr)
        bare = static_cast<ParenExpr*>(bare)->inner;
      if (!bare)
        return CArithmetic::Unknown;
      if (bare->kind == NodeKind::LiteralExpr && static_cast<LiteralExpr*>(bare)->literalKind == TokenKind::Number && bare->token < toks.size())
        return cArithmeticOfText(spelling(bare->token), value);
      if (bare->kind == NodeKind::NameExpr && !static_cast<NameExpr*>(bare)->resolved && bare->token < toks.size() &&
          static_cast<NameExpr*>(bare)->name.parts.size() == 1 && static_cast<NameExpr*>(bare)->name.parts[0].symbol != UINT32_MAX)
        if (std::optional<std::string> text = cMacroTextAt(std::string(symbols.name(static_cast<NameExpr*>(bare)->name.parts[0].symbol)), toks[bare->token].offset))
          return cArithmeticOfText(*text, value);
      if (bare->kind == NodeKind::UnaryExpr && !static_cast<UnaryExpr*>(bare)->isKeyword &&
          (P(static_cast<UnaryExpr*>(bare)->op) == P::Minus || P(static_cast<UnaryExpr*>(bare)->op) == P::Plus))
      {
        std::optional<long long> operand;
        CArithmetic a = cOperandArithmetic(static_cast<UnaryExpr*>(bare)->operand, &operand);
        if (value && operand)
          *value = P(static_cast<UnaryExpr*>(bare)->op) == P::Minus ? (long long)(0ULL - (unsigned long long)*operand) : *operand;
        return a;
      }
      if (bare->kind == NodeKind::BinaryExpr && !static_cast<BinaryExpr*>(bare)->isKeyword)
      {
        auto* b = static_cast<BinaryExpr*>(bare);
        P op = P(b->op);
        if (op == P::Plus || op == P::Minus || op == P::Star || op == P::Slash || op == P::Percent)
        {
          std::optional<long long> l, r;
          CArithmetic a = cUsualArithmetic(cOperandArithmetic(b->lhs, &l), cOperandArithmetic(b->rhs, &r));
          if (value && a == CArithmetic::Integer && l && r)
          {
            unsigned long long ul = (unsigned long long)*l, ur = (unsigned long long)*r;
            if (op == P::Plus || op == P::Minus || op == P::Star)
              *value = (long long)(op == P::Plus ? ul + ur : op == P::Minus ? ul - ur : ul * ur);
            else if (*r != 0 && !(*l == std::numeric_limits<long long>::min() && *r == -1))
              *value = op == P::Slash ? *l / *r : *l % *r;
          }
          return a;
        }
      }
      return cArithmeticOf(e);
    }
    // C's math functions (math.h, C99), by the indexes of their double parameters. C converts an
    // argument there to double (`acos(x)` of a float x is acos((double)x), a double result); kpp's C
    // library declares C++'s float overloads beside some of them where a bare call finds them
    // (clib/CMath.kpp's acos, hypot, rint...: <cmath>'s, for C++ code), so a float argument would
    // take the float one, its float result.
    static const std::vector<int>* cMathDoubleParameters(std::string_view function)
    {
      static const std::vector<int> first = {0}, firstTwo = {0, 1}, all = {0, 1, 2};
      static const std::set<std::string_view> two = {"atan2", "copysign", "fdim", "fmax", "fmin", "fmod", "hypot", "nextafter", "pow", "remainder", "remquo"};
      static const std::set<std::string_view> one = {
        "acos", "acosh", "asin", "asinh", "atan", "atanh", "cbrt", "ceil", "cos", "cosh", "erf", "erfc", "exp", "exp2", "expm1", "fabs", "floor",
        "frexp", "ilogb", "ldexp", "lgamma", "llrint", "llround", "log", "log10", "log1p", "log2", "logb", "lrint", "lround", "modf", "nearbyint",
        "nexttoward", "rint", "round", "scalbln", "scalbn", "sin", "sinh", "sqrt", "tan", "tanh", "tgamma", "trunc"};
      if (function == "fma")
        return &all;
      return two.count(function) ? &firstTwo : one.count(function) ? &first : nullptr;
    }
    // (C's math functions that return an integer: the others return a double, their `f` ones a float)
    static bool cMathReturnsInteger(std::string_view function)
    {
      return function == "ilogb" || function == "lrint" || function == "lround" || function == "llrint" || function == "llround";
    }
    // A call of a function: each argument converted to its parameter, on the side of the function's declaration where
    // the parameter points to a struct each driver defines.
    void cConvertArguments(CallExpr* call, FunctionDecl* f)
    {
      for (size_t a = 0; a < call->args.size() && a < f->params.size(); ++a)
        if (f->params[a]->kind == NodeKind::ParamDecl)
        {
          Type* type = cParameterType(static_cast<ParamDecl*>(f->params[a])->type);
          bool core = cDeclOfTheCore(f, cDriverTagPointee(type));
          cConvert(call->args[a], type, core ? CDriverSide::Core : CDriverSide::Driver);
        }
    }
    // A call through a pointer to a function, a variable's, a parameter's or a struct member's (hidapi's
    // `device->backend->hid_close(device->device)`, which gives the void* it keeps to the backend's `hid_device *`): each
    // argument converted to its parameter as a function's is, on the side of the pointer's declaration where the parameter
    // points to a struct each driver defines. (declared: the variable that a macro's expansion at file scope declares,
    // which the name names, cMacroDeclared: SDL's X11_XrmGetResource)
    void cConvertThroughPointer(CallExpr* call, Expr* callee, Decl* declared = nullptr)
    {
      Decl* d = declared;
      if (!d && callee->kind == NodeKind::NameExpr)
        d = static_cast<NameExpr*>(callee)->resolved;
      else if (!d && callee->kind == NodeKind::MemberExpr)
      {
        auto* m = static_cast<MemberExpr*>(callee);
        if (m->member.parts.size() == 1)
          d = cMemberOf(cTypeOf(m->base), m->member.parts[0].symbol, m->op == P::Arrow);
        if (!d)
          d = m->resolved;
      }
      Type* f = cBare(d ? cDeclType(d) : cTypeOf(callee));
      if (f && f->kind == NodeKind::PointerType)
        f = cBare(static_cast<PointerType*>(f)->pointee);
      if (!f || f->kind != NodeKind::FunctionType)
        return;
      Span<Decl*> params = static_cast<FunctionType*>(f)->params;
      for (size_t a = 0; a < call->args.size() && a < params.size(); ++a)
        if (params[a]->kind == NodeKind::ParamDecl)
        {
          Type* type = cParameterType(static_cast<ParamDecl*>(params[a])->type);
          bool core = d && cDeclOfTheCore(d, cDriverTagPointee(type));
          cConvert(call->args[a], type, core ? CDriverSide::Core : CDriverSide::Driver);
        }
    }
    // A parameter's type as C adjusts it: an array of T a pointer to T (C11 6.7.6.3 7), as cArrayParameters writes it
    // (hidapi's Steam driver gives its `const void *data` to `SetFeatureReport(SDL_HIDAPI_Device *dev, const unsigned char
    // uBuffer[65], ...)`, which C converts as to a `const unsigned char *`); any other as it is.
    Type* cParameterType(Type* t)
    {
      Type* bare = cBare(t);
      if (!bare || bare->kind != NodeKind::ArrayType)
        return t;
      PointerType& pointer = cAdjustedParameters.emplace_back();
      pointer.kind = NodeKind::PointerType;
      pointer.token = bare->token;
      pointer.pointee = static_cast<ArrayType*>(bare)->element;
      return &pointer;
    }
    std::deque<PointerType> cAdjustedParameters; // (cParameterType's pointers, which stay where they are)
    std::deque<PointerType> cAddressTypes; // (cTypeOf's pointers of addresses, `&x`, which stay where they are)
    // A call of C's math functions: each double parameter's argument that is not a double already is
    // converted to one, as C converts it (see cMathDoubleParameters).
    void cMathArguments(CallExpr* call, std::string_view function)
    {
      const std::vector<int>* doubles = cMathDoubleParameters(function);
      if (!doubles)
        return;
      for (int index : *doubles)
      {
        if (size_t(index) >= call->args.size() || cArithmeticOf(call->args[index]) == CArithmetic::Double)
          continue;
        Expr* value = call->args[index];
        Expr* bare = value;
        while (bare->kind == NodeKind::ParenExpr)
          bare = static_cast<ParenExpr*>(bare)->inner;
        uint32_t first = cFirstToken(value);
        bool postfix = bare->kind == NodeKind::NameExpr || bare->kind == NodeKind::MemberExpr || bare->kind == NodeKind::CallExpr ||
                       bare->kind == NodeKind::IndexExpr || bare->kind == NodeKind::LiteralExpr || value->kind == NodeKind::ParenExpr;
        std::string cast = std::string("(double)") + (postfix ? "" : "(");
        // (an argument that starts with a local macro's use, `acos(HALF(c) * 0.5f)`: before its expansion)
        if (toks[first].getKind() == TokenKind::Identifier && first + 1 < toks.size() && toks[first + 1].is(P::LParen) &&
            localMacroAt(std::string(spelling(first)), toks[first].offset))
          cBeforeMacroUse[toks[first].offset] += cast;
        else
          cInsertBefore(toks[first].offset, cast);
        if (!postfix)
          insert(cExpressionEnd(first), ")");
        counts.add("arguments of C's math functions converted to double, as C converts them (C)");
      }
    }
    // Whether the text of a C expression is a double by its spelling: a cast to double (of its first
    // operand, which makes an arithmetic expression a double), a double literal, or a call of C's math
    // functions that return one.
    static bool cDoubleText(std::string_view s)
    {
      while (!s.empty() && isspace((unsigned char)s.front()))
        s.remove_prefix(1);
      while (!s.empty() && isspace((unsigned char)s.back()))
        s.remove_suffix(1);
      if (s.starts_with("(double)"))
        return true;
      std::string_view unsigned_ = !s.empty() && (s[0] == '-' || s[0] == '+') ? s.substr(1) : s; // (a literal's sign)
      bool number = !unsigned_.empty() && (isdigit((unsigned char)unsigned_[0]) || (unsigned_[0] == '.' && unsigned_.size() > 1 && isdigit((unsigned char)unsigned_[1])));
      if (number)
        s = unsigned_;
      for (size_t k = 0; number && k < s.size(); ++k)
        number = isalnum((unsigned char)s[k]) || s[k] == '.' || ((s[k] == '+' || s[k] == '-') && k > 0 && (s[k - 1] == 'e' || s[k - 1] == 'E'));
      if (number && !(s.size() > 1 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')))
        return (s.find('.') != std::string_view::npos || s.find_first_of("eE") != std::string_view::npos) && s.back() != 'f' && s.back() != 'F';
      size_t name = 0;
      while (name < s.size() && (isalnum((unsigned char)s[name]) || s[name] == '_'))
        ++name;
      std::string_view called = s.substr(0, name);
      if (name == 0 || name >= s.size() || s[name] != '(' || s.back() != ')' || !cMathDoubleParameters(called) || cMathReturnsInteger(called))
        return false;
      int depth = 0;
      for (size_t k = name; k < s.size(); ++k)
        if (s[k] == '(')
          ++depth;
        else if (s[k] == ')' && --depth == 0)
          return k + 1 == s.size(); // (the whole text is the one call)
      return false;
    }
    // The calls of C's math functions in a macro's expansion (stb_truetype's STBTT_sqrt(x), vorbis's
    // toBARK(n)), whose arguments the parse never typed: each double parameter's argument converted
    // to double, as C converts it, unless its text is a double already (cDoubleText). The direct
    // calls are typed: cMathArguments.
    std::string cMathArgumentsInText(const std::string& text) const
    {
      std::vector<std::pair<size_t, std::string>> inserts;
      for (size_t i = 0; i < text.size();)
      {
        char c = text[i];
        if (c == '"' || (c == '\'' && !isDigitSeparator(text, i)))
        {
          size_t j = i + 1;
          while (j < text.size() && text[j] != c)
            j += text[j] == '\\' ? 2 : 1;
          i = std::min(j + 1, text.size());
          continue;
        }
        if (c == '/' && i + 1 < text.size() && (text[i + 1] == '/' || text[i + 1] == '*'))
        {
          size_t j = text[i + 1] == '/' ? text.find('\n', i) : text.find("*/", i + 2);
          i = j == std::string::npos ? text.size() : text[i + 1] == '/' ? j : j + 2;
          continue;
        }
        if (!(isalpha((unsigned char)c) || c == '_'))
        {
          ++i;
          continue;
        }
        size_t j = i;
        while (j < text.size() && isIdentChar(text[j]))
          ++j;
        size_t before = i == 0 ? std::string::npos : text.find_last_not_of(" \t\r\n", i - 1);
        bool member = before != std::string::npos && (text[before] == '.' || text[before] == ':' || (text[before] == '>' && before > 0 && text[before - 1] == '-'));
        size_t open = text.find_first_not_of(" \t\r\n", j);
        const std::vector<int>* doubles = !member && open != std::string::npos && text[open] == '(' ? cMathDoubleParameters(std::string_view(text).substr(i, j - i)) : nullptr;
        i = j;
        if (!doubles)
          continue;
        std::vector<std::pair<size_t, size_t>> args;
        size_t k = open + 1, argStart = k;
        bool closed = false;
        for (int depth = 0; k < text.size(); ++k)
        {
          char ch = text[k];
          if (size_t end = commentEnd(text, k); end != std::string::npos)
            k = end - 1; // (a comment: no commas, no literals)
          else if (ch == '"' || (ch == '\'' && !isDigitSeparator(text, k)))
            for (++k; k < text.size() && text[k] != ch; ++k)
              k += text[k] == '\\';
          else if (ch == '(' || ch == '[' || ch == '{')
            ++depth;
          else if (ch == ')' || ch == ']' || ch == '}')
          {
            if (depth == 0)
            {
              closed = ch == ')';
              break;
            }
            --depth;
          }
          else if (ch == ',' && depth == 0)
          {
            args.push_back({argStart, k});
            argStart = k + 1;
          }
        }
        if (!closed)
          continue;
        args.push_back({argStart, k});
        for (int index : *doubles)
        {
          if (size_t(index) >= args.size())
            continue;
          auto [b, e] = args[index];
          while (b < e && isspace((unsigned char)text[b]))
            ++b;
          while (e > b && isspace((unsigned char)text[e - 1]))
            --e;
          std::string_view arg = std::string_view(text).substr(b, e - b);
          if (arg.empty() || cDoubleText(arg))
            continue;
          // (a name or a parenthesized whole takes the cast as it is; anything else in parentheses)
          bool whole = std::all_of(arg.begin(), arg.end(), [](char ch) { return isIdentChar(ch); });
          if (!whole && arg.front() == '(')
          {
            int depth = 0;
            size_t close = 0;
            for (; close < arg.size(); ++close)
              if (arg[close] == '(')
                ++depth;
              else if (arg[close] == ')' && --depth == 0)
                break;
            whole = close + 1 == arg.size();
          }
          inserts.push_back({b, whole ? "(double)" : "(double)("});
          if (!whole)
            inserts.push_back({e, ")"});
        }
      }
      if (inserts.empty())
        return text;
      std::stable_sort(inserts.begin(), inserts.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
      std::string out;
      size_t pos = 0;
      for (const auto& [at, s] : inserts)
      {
        out.append(text, pos, at - pos);
        out += s;
        pos = at;
      }
      out.append(text, pos, std::string::npos);
      return out;
    }
    void cWalkExprs(Span<Expr*> es)
    {
      for (Expr* e : es)
        cWalkExpr(e);
    }
    void cWalkExpr(Expr* e)
    {
      if (!e)
        return;
      switch (e->kind)
      {
        case NodeKind::ParenExpr: cWalkExpr(static_cast<ParenExpr*>(e)->inner); break;
        case NodeKind::CallExpr:
        {
          auto* call = static_cast<CallExpr*>(e);
          cWalkExpr(call->callee);
          cWalkExprs(call->args);
          Expr* callee = cCalled(call->callee);
          if (callee->kind == NodeKind::NameExpr && !static_cast<NameExpr*>(callee)->resolved &&
              static_cast<NameExpr*>(callee)->name.parts.size() == 1 && static_cast<NameExpr*>(callee)->name.parts[0].symbol != UINT32_MAX)
          {
            // (not a macro of the name: vorbis's os.h makes rint `floor((x)+0.5f)` on Windows, its argument as it is)
            std::string written(symbols.name(static_cast<NameExpr*>(callee)->name.parts[0].symbol));
            bool macro = callee->token >= toks.size() || localMacroAt(written, toks[callee->token].offset);
            // (the function an object-like macro of the name names, as the call's type has it, cAliasedCallee: OpenSSL's
            // bss_file.c calls `UP_fclose(a->ptr)` of its BIO's void* ptr, bio_local.h's `#define UP_fclose fclose` off
            // Windows, and legacy_blake2.c's `#define blake2s_update ossl_blake2s_update` takes EVP_MD_CTX_get0_md_data's
            // void* as its BLAKE2S_CTX*)
            std::string called = macro ? written : cAliasedCallee(written, toks[callee->token].offset);
            std::string_view name = called;
            // (a system function as kpp's C import declares it: its pointer parameters take what C converts, OpenSSL's
            // `SSL_SESSION_free(ptr)` a void* ptr)
            auto declared = cSystemDeclarations && !macro ? cSystemDeclarations->find(called) : std::map<std::string, FunctionDecl*>::const_iterator();
            if (cSystemDeclarations && !macro && declared != cSystemDeclarations->end())
            {
              // (and its enumeration parameters an integer: glibc's `getrlimit(resource, &limit)` of an int resource, whose
              // parameter is an __rlimit_resource_t, an enumeration with _GNU_SOURCE)
              for (size_t a = 0; a < call->args.size() && a < declared->second->params.size(); ++a)
                if (declared->second->params[a]->kind == NodeKind::ParamDecl)
                  if (Type* type = cParameterType(static_cast<ParamDecl*>(declared->second->params[a])->type);
                      !cIntegerToEnumeration(call->args[a], type) && !cZeroMacroToNullPointer(call->args[a], type))
                    cConvertPointer(call->args[a], type);
            }
            else if (Decl* d = macro ? nullptr : cMacroDeclared(called))
            {
              // (one that a macro's expansion at file scope declares, a function or a pointer to one: SDL_x11dyn.h's
              // SDL_X11_SYM, `extern SDL_DYNX11FN_##fn X11_##fn;`, whose X11_XrmGetResource takes the literals SDL
              // gives it as char*)
              if (d->kind == NodeKind::FunctionDecl)
                cConvertArguments(call, static_cast<FunctionDecl*>(d));
              else
                cConvertThroughPointer(call, callee, d);
            }
            else if (FunctionDecl* f = called != written ? cLibraryFunction(called) : nullptr)
              cConvertArguments(call, f); // (the library's function a macro names, which the parse does not resolve)
            else if (FunctionDecl* own = !macro ? cOwnFunction(written) : nullptr)
              cConvertArguments(call, own); // (this file's, which the parse resolved to none of the program's: cOwnFunction)
            else if (const std::map<int, std::string>* parameters = cLibraryPointerParameters(name))
            {
              for (const auto& [index, spelled] : *parameters)
                if (size_t(index) < call->args.size() && cIsVoidPointer(cTypeOf(call->args[index])))
                  cCast(call->args[index], spelled);
            }
            else if (const LocalMacro* lm = macro && callee->token < toks.size() ? localMacroAt(written, toks[callee->token].offset) : nullptr)
            {
              // (a macro's argument, as the function its body gives it to takes it: cMacroParameterTargets)
              for (const auto& [index, type] : cMacroParameterTargets(*lm, toks[callee->token].offset))
                if (index < call->args.size() && !cIntegerToEnumeration(call->args[index], type) &&
                    !cZeroMacroToNullPointer(call->args[index], type))
                  cConvertPointer(call->args[index], type);
            }
            if (!macro)
              cMathArguments(call, name);
          }
          if (callee->kind == NodeKind::NameExpr && static_cast<NameExpr*>(callee)->resolved &&
              static_cast<NameExpr*>(callee)->resolved->kind == NodeKind::FunctionDecl)
          {
            // (a call of a function-like macro of the file's, or of a header's, that one of the program's functions is
            // named as too: C calls the macro, whose arguments go as the function its body gives them to takes them,
            // cMacroParameterTargets, where the parse takes the function: OpenSSL's bss_dgram_pair.c `#define
            // ring_buf_push(r, num_bytes) ring_buf_push_pop((r), 0, (num_bytes))` of its own struct ring_buf, beside
            // ring_buf.h's function ring_buf_push of another struct ring_buf, the QUIC streams'; not `(name)(...)`, which
            // C does not expand)
            auto* named = static_cast<NameExpr*>(callee);
            const LocalMacro* lm = call->callee == callee && named->name.parts.size() == 1 && named->name.parts[0].symbol != UINT32_MAX &&
                                           callee->token < toks.size()
                                     ? localMacroAt(std::string(symbols.name(named->name.parts[0].symbol)), toks[callee->token].offset)
                                     : nullptr;
            if (lm && !lm->system && !lm->params.empty())
            {
              for (const auto& [index, type] : cMacroParameterTargets(*lm, toks[callee->token].offset))
                if (index < call->args.size() && !cIntegerToEnumeration(call->args[index], type) &&
                    !cZeroMacroToNullPointer(call->args[index], type))
                  cConvertPointer(call->args[index], type);
            }
            else
              cConvertArguments(call, cOwnFunctionFor(static_cast<FunctionDecl*>(named->resolved)));
          }
          else if (FunctionDecl* own = cOwnFunctionDeclaredByType(callee))
            cConvertArguments(call, own);
          else if (FunctionDecl* named = cFunctionOfMacroUse(callee)) // (`OPGEN(PUSH_P)(ctx, p)`)
            cConvertArguments(call, named);
          else if (callee->kind != NodeKind::NameExpr || static_cast<NameExpr*>(callee)->resolved)
            cConvertThroughPointer(call, callee);
          break;
        }
        case NodeKind::IndexExpr:
          cWalkExpr(static_cast<IndexExpr*>(e)->base);
          cWalkExprs(static_cast<IndexExpr*>(e)->args);
          cDriverBaseCast(static_cast<IndexExpr*>(e)->base);
          break;
        case NodeKind::MemberExpr:
          cWalkExpr(static_cast<MemberExpr*>(e)->base);
          if (static_cast<MemberExpr*>(e)->op == P::Arrow)
            cDriverBaseCast(static_cast<MemberExpr*>(e)->base);
          break;
        case NodeKind::UnaryExpr:
        {
          auto* u = static_cast<UnaryExpr*>(e);
          cWalkExpr(u->operand);
          if (!u->isKeyword && !u->postfix && P(u->op) == P::Star)
            cDriverDerefCast(u->operand);
          break;
        }
        case NodeKind::BinaryExpr:
        {
          auto* b = static_cast<BinaryExpr*>(e);
          cCastOfUnary(b);
          cWalkExpr(b->lhs);
          cWalkExpr(b->rhs);
          if (!b->isKeyword && b->op == uint32_t(P::Assign))
            cConvert(b->rhs, cTypeOf(b->lhs), cDriverSideOf(b->lhs), {cFirstToken(b->lhs), cLastToken(b->lhs)});
          if (!b->isKeyword && (P(b->op) == P::EqEq || P(b->op) == P::NotEq))
          {
            cDriverComparison(b->lhs, b->rhs);
            if (!cZeroMacroToNullPointer(b->rhs, cTypeOf(b->lhs)))
              cZeroMacroToNullPointer(b->lhs, cTypeOf(b->rhs));
          }
          break;
        }
        case NodeKind::ConditionalExpr:
        {
          auto* c = static_cast<ConditionalExpr*>(e);
          cWalkExpr(c->cond);
          cWalkExpr(c->then);
          cWalkExpr(c->else_);
          break;
        }
        case NodeKind::CastExpr:
        {
          auto* cast = static_cast<CastExpr*>(e);
          cWalkExpr(cast->operand);
          cParenthesizedCastOperand(cast->operand);
          cCompoundLiteralOfMacro(cast);
          break;
        }
        case NodeKind::SizeofExpr: cWalkExpr(static_cast<SizeofExpr*>(e)->operand); break;
        case NodeKind::BraceInitExpr:
          cArrayDesignators(static_cast<BraceInitExpr*>(e));
          cWalkExprs(static_cast<BraceInitExpr*>(e)->args);
          break;
        case NodeKind::FunctionalCastExpr:
        {
          auto* literal = static_cast<FunctionalCastExpr*>(e);
          if (literal->braced && literal->args.size() == 1 && literal->args[0]->kind == NodeKind::BraceInitExpr)
            cBracesTypes.emplace(static_cast<BraceInitExpr*>(literal->args[0]), literal->type);
          cWalkExprs(literal->args);
          if (literal->braced && literal->token < toks.size() && toks[literal->token].is(P::LParen))
            cCompoundLiteral(literal);
          break;
        }
        default: break;
      }
    }
    // C: a compound literal `(T){...}` (the parse reads one of a type's name only), written `T{...}`, as kpp builds a
    // value: SDL's `return (VkComponentMapping){...};` and `X11_XSyncCreateCounter(display, (XSyncValue){0, 0})`. Without
    // its parentheses, and without the `struct` or `union` of an elaborated name (`(struct Point){1, 2}` is `Point{1, 2}`,
    // as `struct Point{` would define one); its braces converted as an initializer's of T are.
    void cCompoundLiteral(FunctionalCastExpr* literal)
    {
      if (literal->args.size() != 1 || literal->args[0]->kind != NodeKind::BraceInitExpr ||
          literal->type->kind != NodeKind::NamedType)
        return;
      uint32_t open = literal->token, type = literal->type->token, brace = literal->args[0]->token;
      uint32_t close = brace;
      while (close > type && (close == brace || toks[close].getKind() == TokenKind::Directive))
        --close;
      if (close <= type || !toks[close].is(P::RParen) || !toks[brace].is(P::LBrace))
        return;
      remove(toks[open].offset, toks[type].offset - toks[open].offset);
      if (toks[type].is(Kw::struct_) || toks[type].is(Kw::union_) || toks[type].is(Kw::enum_))
        remove(toks[type].offset, toks[type + 1].offset - toks[type].offset);
      remove(toks[close].offset, toks[brace].offset - toks[close].offset);
      cBracedInitializer(static_cast<BraceInitExpr*>(literal->args[0]), literal->type);
      counts.add("compound literals written T{...} (C)");
    }
    // C: a compound literal whose braces a macro holds, `(VkComponentMapping)IDENTITY_SWIZZLE` (SDL_gpu_vulkan.c's
    // `#define IDENTITY_SWIZZLE { VK_COMPONENT_SWIZZLE_IDENTITY, ... }`), which the parse reads as a cast of a name: the
    // macro is written out at its use, and the parentheses go as a compound literal's do (cCompoundLiteral),
    // `VkComponentMapping{ ... }`; they stayed, `(VkComponentMapping){ ... }`, a parenthesised name before braces.
    void cCompoundLiteralOfMacro(CastExpr* cast)
    {
      if (cast->operand->kind != NodeKind::NameExpr || cast->type->kind != NodeKind::NamedType)
        return;
      auto* name = static_cast<NameExpr*>(cast->operand);
      if (name->name.parts.size() != 1 || name->name.parts[0].symbol == UINT32_MAX || name->token >= toks.size())
        return;
      std::string spelled(symbols.name(name->name.parts[0].symbol));
      std::optional<std::string> body = cNamedConstant(spelled) ? std::nullopt : cMacroTextAt(spelled, toks[name->token].offset);
      if (!body || !cOneBraceList(trimmed(*body)))
        return;
      uint32_t open = cast->token, type = cast->type->token, close = name->token;
      while (close > type && (close == name->token || toks[close].getKind() == TokenKind::Directive))
        --close;
      if (close <= type || !toks[open].is(P::LParen) || !toks[close].is(P::RParen))
        return;
      remove(toks[open].offset, toks[type].offset - toks[open].offset);
      if (toks[type].is(Kw::struct_) || toks[type].is(Kw::union_) || toks[type].is(Kw::enum_))
        remove(toks[type].offset, toks[type + 1].offset - toks[type].offset);
      remove(toks[close].offset, toks[name->token].offset - toks[close].offset);
      counts.add("compound literals whose braces a macro holds written T{...} (C)");
    }
    // C: a macro's expansion at file scope in a file whose statics are its own (cPrivate: a source, or a header given
    // alone) with the word `static` beginning a declaration (at its start, or after a `;` or a `}` outside every bracket)
    // written `private`, as writePrivate writes a static the parse reads: SDL_render_vulkan.c's `VULKAN_FUNCTIONS()` of
    // `static PFN_##name name = NULL;`, whose `static PFN_vkCreateInstance vkCreateInstance` stayed, which kpp reads as
    // the program's name (SDL_gpu_vulkan.c's of the name was then an error). A static inside a function the expansion
    // defines stays, and so does one a header the file includes names (shared, cSharedStatics). written counts the words.
    static std::string cPrivateStatics(const std::string& expansion, const std::set<std::string>* shared, int& written)
    {
      std::string out;
      out.reserve(expansion.size() + 16);
      int depth = 0;
      bool declarationStart = true;
      for (size_t i = 0; i < expansion.size();)
      {
        char c = expansion[i];
        size_t end = i + 1;
        if (c == '"' || c == '\'')
        {
          while (end < expansion.size() && expansion[end] != c)
            end += expansion[end] == '\\' ? 2 : 1;
          end = std::min(end + 1, expansion.size());
        }
        else if (c == '/' && i + 1 < expansion.size() && (expansion[i + 1] == '*' || expansion[i + 1] == '/'))
        {
          bool block = expansion[i + 1] == '*'; // (a comment, the marks of a use inside it too, is no word of a declaration)
          size_t close = block ? expansion.find("*/", i + 2) : expansion.find('\n', i + 2);
          end = close == std::string::npos ? expansion.size() : close + (block ? 2 : 0);
          out.append(expansion, i, end - i);
          i = end;
          continue;
        }
        else if (isalpha((unsigned char)c) || c == '_')
        {
          while (end < expansion.size() && (isalnum((unsigned char)expansion[end]) || expansion[end] == '_'))
            ++end;
          if (depth == 0 && declarationStart && expansion.compare(i, end - i, "static") == 0 &&
              !(shared && shared->count(cDeclaredNameIn(expansion, end))))
          {
            out += "private";
            ++written;
            declarationStart = false;
            i = end;
            continue;
          }
        }
        else if (c == '(' || c == '[' || c == '{')
          ++depth;
        else if ((c == ')' || c == ']' || c == '}') && depth > 0)
          --depth;
        out.append(expansion, i, end - i);
        if (!isspace((unsigned char)c))
          declarationStart = depth == 0 && (c == ';' || c == '}');
        i = end;
      }
      return out;
    }
    // C: a macro's expansion at file scope that declares a function through its type's alias before defining it, OpenSSL's
    // providers' (MAKE_ENCODER's `static OSSL_FUNC_encoder_encode_fn rsa_to_PrivateKeyInfo_der_encode;`, then `static int
    // rsa_to_PrivateKeyInfo_der_encode(void *ctx, ...) { ... }`): the declaration goes, as functionDeclaredByType removes
    // one the parse reads; kpp read it as a variable of the function's name, "declared twice" (1,361 errors of kpp's check
    // of OpenSSL's conversion). A declaration is one at the expansion's top level of words only and one name, `[static]
    // T NAME;` (no pointer, bound, initializer, typedef or tag), and it goes when the expansion defines a function of its
    // name (`NAME(...) {`), the file does (defined), or, without static, another file (definedFunctions): C refuses an
    // object and a function of one name in one scope, and a program that links has no object of a function's name, so T
    // is a function type. Its line breaks stay. removed counts the declarations. The functions the expansion defines join
    // defined, the file's, for the expansions after it: cipher_aes.c's IMPLEMENT_cts_cipher declares `static
    // OSSL_FUNC_cipher_get_params_fn aes_256_cbc_get_params;` again after IMPLEMENT_generic_cipher defined it.
    static std::string cFunctionsDeclaredByTypeIn(const std::string& expansion, std::set<std::string>& defined,
                                                  const std::set<std::string>* definedFunctions, int& removed)
    {
      struct Piece
      {
        size_t begin = 0, end = 0; // (a top-level declaration's text, its `;` included)
        std::string name;
        bool isStatic = false;
      };
      std::vector<Piece> declarations;
      std::set<std::string> definedHere;
      auto skipQuoted = [&](size_t i)
      {
        char quote = expansion[i];
        size_t end = i + 1;
        while (end < expansion.size() && expansion[end] != quote)
          end += expansion[end] == '\\' ? 2 : 1;
        return std::min(end + 1, expansion.size());
      };
      int depth = 0;
      size_t start = 0; // (where the top-level piece being read starts)
      std::vector<std::string> words;
      bool onlyWords = true;
      std::string lastWord; // (the word just before a top-level `(`: a function's name if a `{` follows its `)`)
      for (size_t i = 0; i < expansion.size();)
      {
        char c = expansion[i];
        if (c == '"' || c == '\'')
        {
          i = skipQuoted(i);
          onlyWords = onlyWords && depth > 0;
          continue;
        }
        if (c == '/' && i + 1 < expansion.size() && (expansion[i + 1] == '*' || expansion[i + 1] == '/'))
        {
          bool block = expansion[i + 1] == '*';
          size_t close = block ? expansion.find("*/", i + 2) : expansion.find('\n', i + 2);
          i = close == std::string::npos ? expansion.size() : close + (block ? 2 : 0);
          continue;
        }
        if (isalpha((unsigned char)c) || c == '_')
        {
          size_t end = i + 1;
          while (end < expansion.size() && (isalnum((unsigned char)expansion[end]) || expansion[end] == '_'))
            ++end;
          std::string word = expansion.substr(i, end - i);
          if (depth == 0)
          {
            size_t open = expansion.find_first_not_of(" \t\r\n", end);
            if ((word == "__attribute__" || word == "__declspec") && open != std::string::npos && expansion[open] == '(')
            {
              int inner = 0; // (an attribute's parentheses: no word of the declaration)
              for (; open < expansion.size(); ++open)
                if (expansion[open] == '(')
                  ++inner;
                else if (expansion[open] == ')' && --inner == 0)
                  break;
              i = std::min(open + 1, expansion.size());
              continue;
            }
            words.push_back(word);
            lastWord = word;
          }
          i = end;
          continue;
        }
        if (c == '(' || c == '[' || c == '{')
        {
          if (depth == 0 && c == '(' && !lastWord.empty())
          {
            int inner = 0;
            size_t close = i;
            for (; close < expansion.size(); ++close)
              if (size_t end = commentEnd(expansion, close); end != std::string::npos)
                close = end - 1; // (a comment: no parentheses, no literals)
              else if (expansion[close] == '"' || expansion[close] == '\'')
                close = skipQuoted(close) - 1;
              else if (expansion[close] == '(')
                ++inner;
              else if (expansion[close] == ')' && --inner == 0)
                break;
            size_t after = close < expansion.size() ? expansion.find_first_not_of(" \t\r\n", close + 1) : std::string::npos;
            if (after != std::string::npos && expansion[after] == '{')
              definedHere.insert(lastWord);
          }
          if (depth == 0)
            onlyWords = false;
          ++depth;
          ++i;
          continue;
        }
        if ((c == ')' || c == ']' || c == '}') && depth > 0)
        {
          if (--depth == 0 && c == '}')
          {
            start = i + 1; // (a definition's or a type's body ends a top-level piece)
            words.clear();
            onlyWords = true;
            lastWord.clear();
          }
          ++i;
          continue;
        }
        if (depth == 0 && c == ';')
        {
          bool tag = std::any_of(words.begin(), words.end(), [](const std::string& w)
                                 { return w == "typedef" || w == "struct" || w == "union" || w == "enum"; });
          if (onlyWords && words.size() >= 2 && !tag)
          {
            size_t begin = expansion.find_first_not_of(" \t\r\n", start);
            declarations.push_back({begin, i + 1, words.back(), std::find(words.begin(), words.end(), "static") != words.end()});
          }
          start = i + 1;
          words.clear();
          onlyWords = true;
          lastWord.clear();
          ++i;
          continue;
        }
        if (depth == 0 && !isspace((unsigned char)c))
          onlyWords = false;
        ++i;
      }
      std::string out = expansion;
      for (auto it = declarations.rbegin(); it != declarations.rend(); ++it)
      {
        bool function = definedHere.count(it->name) || defined.count(it->name) ||
                        (!it->isStatic && definedFunctions && definedFunctions->count(it->name));
        if (!function)
          continue;
        size_t end = it->end;
        while (end < out.size() && (out[end] == ' ' || out[end] == '\t'))
          ++end; // (and the spaces after it, which would indent what follows)
        std::string breaks(size_t(std::count(out.begin() + it->begin, out.begin() + end, '\n')), '\n');
        out.replace(it->begin, end - it->begin, breaks);
        ++removed;
      }
      defined.insert(definedHere.begin(), definedHere.end());
      return out;
    }
    // The name a declaration in a macro's expansion declares, its words from `from` on: the last before its parameters,
    // initializer, bounds or end, past GCC's and MSVC's attributes, or the one after `(*` (a pointer to a function).
    static std::string cDeclaredNameIn(const std::string& text, size_t from)
    {
      std::string name;
      for (size_t i = from; i < text.size();)
      {
        char c = text[i];
        if (isalpha((unsigned char)c) || c == '_')
        {
          size_t end = i;
          while (end < text.size() && (isalnum((unsigned char)text[end]) || text[end] == '_'))
            ++end;
          std::string word = text.substr(i, end - i);
          i = end;
          size_t open = text.find_first_not_of(" \t", i);
          if ((word == "__attribute__" || word == "__declspec") && open != std::string::npos && text[open] == '(')
          {
            for (int depth = 0; open < text.size(); ++open)
              if (text[open] == '(')
                ++depth;
              else if (text[open] == ')' && --depth == 0)
                break;
            i = open + 1;
            continue;
          }
          name = word;
          continue;
        }
        if (c == '(')
        {
          size_t next = text.find_first_not_of(" \t", i + 1);
          if (next == std::string::npos || text[next] != '*')
            return name;
          i = next + 1;
          continue;
        }
        if (c == '=' || c == ';' || c == '[' || c == '{' || c == ',' || c == ')')
          return name;
        ++i;
      }
      return name;
    }
    // Whether text is one brace list, `{ ... }`, its first brace closed by its last character (not `{ 1 }, { 2 }`).
    static bool cOneBraceList(const std::string& text)
    {
      if (text.size() < 2 || text.front() != '{' || text.back() != '}')
        return false;
      int depth = 0;
      for (size_t i = 0; i < text.size(); ++i)
      {
        char c = text[i];
        if (size_t end = commentEnd(text, i); end != std::string::npos)
        {
          i = end - 1; // (a comment: no braces, no literals)
          continue;
        }
        if (c == '"' || c == '\'')
        {
          for (++i; i < text.size() && text[i] != c; ++i)
            if (text[i] == '\\')
              ++i;
          continue;
        }
        if (c == '{')
          ++depth;
        else if (c == '}' && --depth == 0)
          return i + 1 == text.size();
      }
      return false;
    }
    // C: an array's elements designated, `[N] = value` (SDL_shaders_gpu.c's shader tables, `[VERT_SHADER_LINEPOINT] = {`):
    // kpp's braces give an array its elements in order, so a designator goes where N is the element's place, the one
    // after the element before it (the first's 0), N an integer written as one or an enumerator whose value is known
    // (cEnumeratorValues; not a name that is a macro there). A value is one element where it has braces of its own, or
    // where the elements are scalars; any other may run on into an element's members (C's brace elision: `{ 1, [1] = 3, 4 }`
    // of an array of pairs gives the first pair's x and the second pair), so its place is not known. The types of braces
    // known: a variable's, a compound literal's and an element's of those that are arrays (cBracesTypes). Any other
    // designator is an error: an element out of its place, or one that leaves others to C's zeroes before it, has no kpp
    // of that meaning.
    std::map<const BraceInitExpr*, Type*> cBracesTypes;
    void cArrayDesignators(BraceInitExpr* braces)
    {
      auto known = cBracesTypes.find(braces);
      Type* type = known == cBracesTypes.end() ? nullptr : cBare(known->second);
      Type* element = type && type->kind == NodeKind::ArrayType ? static_cast<ArrayType*>(type)->element : nullptr;
      if (element)
        for (Expr* a : braces->args)
          if (a && a->kind == NodeKind::BraceInitExpr)
            cBracesTypes.emplace(static_cast<BraceInitExpr*>(a), element);
      if (braces->indexes.empty())
        return;
      Type* scalar = element ? cBare(element) : nullptr;
      auto braced = [](Expr* a) { return a && a->kind == NodeKind::BraceInitExpr; };
      bool elements = (scalar && (scalar->kind == NodeKind::PointerType || cArithmeticOfType(scalar) != CArithmetic::Unknown)) ||
                      std::all_of(braces->args.begin(), braces->args.end(), braced);
      int64_t place = 0;
      for (size_t a = 0; a < braces->indexes.size() && a < braces->args.size(); ++a, ++place)
      {
        Expr* index = braces->indexes[a];
        if (!index)
          continue;
        uint32_t open = index->token;
        while (open > 0 && !toks[open].is(P::LBracket))
          --open;
        uint32_t close = open;
        for (int depth = 0; close < toks.size(); ++close)
          if (toks[close].is(P::LBracket))
            ++depth;
          else if (toks[close].is(P::RBracket) && --depth == 0)
            break;
        std::string designator = "an array designator, `" + std::string(text.substr(toks[open].offset, toks[close].offset + 1 -
                                 toks[open].offset)) + "`, ";
        bool macro = false;
        for (uint32_t k = open + 1; k < close; ++k)
          if (toks[k].getKind() == TokenKind::Identifier)
            if (std::string name(spelling(k)); objectMacros.count(name) && macroHoldsAt(name, toks[k].offset))
              macro = true;
        std::optional<int64_t> value =
          cEnumeratorValues && !macro ? cIntegerConstant(index, toks, text, *cEnumeratorValues) : std::nullopt;
        if (!elements)
          error(toks[open].offset, designator + "among values that the conversion does not count as the array's elements (a "
                "value without braces of its own is one element of an array of scalars, of a variable's or a compound "
                "literal's own type): kpp's braces give an array its elements in order, without designators");
        else if (!value)
          error(toks[open].offset, designator + "whose index the conversion does not read (an integer written as one, or an "
                "enumerator of literals): kpp's braces give an array its elements in order, without designators");
        else if (*value != place)
          error(toks[open].offset, designator + "of element " + std::to_string(*value) + " where the braces are at element " +
                std::to_string(place) + ": kpp's braces give an array its elements in order, without designators");
        else if (close + 2 < toks.size() && toks[close + 1].is(P::Assign))
        {
          remove(toks[open].offset, toks[close + 2].offset - toks[open].offset);
          counts.add("array designators of elements in their place dropped (C)");
        }
      }
    }
    void cWalkVariable(Decl* d)
    {
      if (d->kind != NodeKind::VariableDecl)
        return;
      auto* v = static_cast<VariableDecl*>(d);
      if (v->init && v->init->kind == NodeKind::BraceInitExpr)
        cBracesTypes.emplace(static_cast<BraceInitExpr*>(v->init), v->type);
      cWalkExpr(v->init);
      if (v->init && v->init->kind == NodeKind::BraceInitExpr)
        cBracedInitializer(static_cast<BraceInitExpr*>(v->init), v->type);
      else if (!v->bracedInit)
        cConvert(v->init, v->type, CDriverSide::Driver, cDeclaredName(v));
    }
    // The token of a variable's name in its declaration, before its initializer (`void (*handler)(int) = ...`), or none.
    CAssigned cDeclaredName(VariableDecl* v) const
    {
      if (!v->init || v->name.empty() || v->name.last().symbol == UINT32_MAX)
        return {};
      uint32_t end = cFirstToken(v->init);
      for (uint32_t k = v->token; k < end && k < toks.size(); ++k)
        if (toks[k].getKind() == TokenKind::Identifier && spelling(k) == symbols.name(v->name.last().symbol))
          return {k, k};
      return {};
    }
    // C: an enumeration's value stepped by ++ or -- where the value goes unused, a statement's or a for's step (curl's
    // `for(i = (enum dupstring)0; i < STRING_LAST; i++)`, http.c's `http->sending++` of a member's anonymous enumeration):
    // C reads `i = i + 1`, the int converted back to the enumeration as on assignment, which kpp, as C++, refuses ("a value
    // of type int32 does not convert to the enumeration dupstring without a cast"). Written so, `i = (dupstring)(i + 1)`,
    // the operand's text with the conversion's edits in it (run(): cEnumerationSteps), the type as cSpelling names it or
    // decltype of the operand where it has no name. An operand that is a name or a chain of members of one (`a.b`,
    // `a->b`), so that writing it twice reads the same object; any other stays an error of kpp's. A compound assignment
    // likewise (SDL3's X11 driver keeps its window's pending operations as bits of an anonymous enumeration,
    // `data->pending_operation |= X11_PENDING_OP_MOVE;`, `&= ~X11_PENDING_OP_MOVE;`): `x = (T)(x | v)`, also of the
    // object such an operand points to, where the enumeration has a name (OpenSSL's tls13groupselection_test.c
    // `*server_response *= HRR;` of its `enum SERVER_RESPONSE *server_response`: `*server_response =
    // (SERVER_RESPONSE)(*server_response * HRR)`; decltype of `*p` would be a reference).
    struct CEnumerationStep
    {
      uint32_t operandBegin, operandEnd, opBegin, opEnd;
      bool postfix, increment;
      std::string type;     // (empty: decltype of the operand)
      std::string compound; // a compound assignment's operator (`|`), whose value ends at valueEnd; empty for ++ and --
      uint32_t valueEnd = 0;
    };
    std::vector<CEnumerationStep> cEnumerationSteps;
    // The last token of an operand's tokens from first: a name, then `.` or `->` and a name, as many times as there are;
    // UINT32_MAX where first is no name.
    uint32_t cMemberChainEnd(uint32_t first) const
    {
      if (first >= toks.size() || toks[first].getKind() != TokenKind::Identifier)
        return UINT32_MAX;
      uint32_t last = first;
      while (last + 2 < toks.size() && (toks[last + 1].is(P::Dot) || toks[last + 1].is(P::Arrow)) &&
             toks[last + 2].getKind() == TokenKind::Identifier)
        last += 2;
      return last;
    }
    void cEnumerationStep(Expr* e)
    {
      while (e && e->kind == NodeKind::ParenExpr)
        e = static_cast<ParenExpr*>(e)->inner;
      if (!e)
        return;
      if (e->kind == NodeKind::BinaryExpr && !static_cast<BinaryExpr*>(e)->isKeyword && P(static_cast<BinaryExpr*>(e)->op) == P::Comma)
      {
        cEnumerationStep(static_cast<BinaryExpr*>(e)->lhs);
        cEnumerationStep(static_cast<BinaryExpr*>(e)->rhs);
        return;
      }
      std::function<bool(Expr*)> plain = [&](Expr* x)
      {
        if (x->kind == NodeKind::NameExpr)
          return static_cast<NameExpr*>(x)->name.parts.size() == 1;
        return x->kind == NodeKind::MemberExpr && static_cast<MemberExpr*>(x)->member.parts.size() == 1 && plain(static_cast<MemberExpr*>(x)->base);
      };
      if (e->kind == NodeKind::BinaryExpr)
      {
        cEnumerationCompoundAssignment(static_cast<BinaryExpr*>(e), plain);
        return;
      }
      if (e->kind != NodeKind::UnaryExpr)
        return;
      auto* u = static_cast<UnaryExpr*>(e);
      if (u->isKeyword || (P(u->op) != P::PlusPlus && P(u->op) != P::MinusMinus))
        return;
      if (!plain(u->operand))
        return;
      Type* type = cTypeOf(u->operand);
      EnumDecl* enumeration = cEnumerationOf(type);
      if (!enumeration || enumeration->isClass)
        return;
      uint32_t first = u->postfix ? cFirstToken(u->operand) : u->token + 1, last = cMemberChainEnd(first);
      if (last == UINT32_MAX)
        return;
      uint32_t op = u->postfix ? last + 1 : u->token;
      if (op >= toks.size() || !(toks[op].is(P::PlusPlus) || toks[op].is(P::MinusMinus)) || (!u->postfix && op + 1 != first))
        return;
      std::string spelled = enumeration->name.empty() ? std::string() : cSpelling(cWithoutQualifiers(type));
      if (spelled.rfind("__anon", 0) == 0) // (the parser's name of an anonymous one, which the code cannot name)
        spelled.clear();
      cEnumerationSteps.push_back({toks[first].offset, endOffset(last), toks[op].offset, endOffset(op), bool(u->postfix), P(u->op) == P::PlusPlus, spelled});
      counts.add("C enumerations stepped by ++ or -- written as C reads them (C)");
    }
    void cEnumerationCompoundAssignment(BinaryExpr* b, const std::function<bool(Expr*)>& plain)
    {
      static const std::map<P, const char*> operators = {
        {P::PipeAssign, "|"}, {P::AmpAssign, "&"},  {P::CaretAssign, "^"}, {P::PlusAssign, "+"}, {P::MinusAssign, "-"},
        {P::StarAssign, "*"}, {P::SlashAssign, "/"}, {P::PercentAssign, "%"}, {P::ShlAssign, "<<"}, {P::ShrAssign, ">>"}};
      auto written = b->isKeyword ? operators.end() : operators.find(P(b->op));
      auto* deref = b->lhs && b->lhs->kind == NodeKind::UnaryExpr ? static_cast<UnaryExpr*>(b->lhs) : nullptr;
      bool pointed = deref && !deref->isKeyword && !deref->postfix && deref->op == uint32_t(P::Star) &&
                     deref->operand && plain(deref->operand); // (`*p`)
      if (written == operators.end() || !b->rhs || !(pointed || plain(b->lhs)))
        return;
      Type* type = cTypeOf(b->lhs);
      EnumDecl* enumeration = cEnumerationOf(type);
      if (!enumeration || enumeration->isClass)
        return;
      uint32_t first = cFirstToken(b->lhs), last = cMemberChainEnd(pointed ? first + 1 : first);
      if (last == UINT32_MAX || (pointed && !toks[first].is(P::Star)))
        return;
      uint32_t op = last + 1;
      if (op >= toks.size() || !toks[op].is(written->first) || cFirstToken(b->rhs) != op + 1)
        return;
      std::string spelled = enumeration->name.empty() ? std::string() : cSpelling(cWithoutQualifiers(type));
      if (spelled.rfind("__anon", 0) == 0)
        spelled.clear();
      if (pointed && spelled.empty())
        return;
      cEnumerationSteps.push_back({toks[first].offset, endOffset(last), toks[op].offset, endOffset(op), false, false, spelled,
                                   written->second, cExpressionEnd(op + 1)});
      counts.add("C enumerations given a compound assignment written as C reads it (C)");
    }
    // C: a goto that jumps forward past a local's initialization into its scope, to the cleanup at the function's end
    // (SDL3's portal dialog: `if (!signal_id) goto incorrect_type; ... SignalCallback *data = SDL_malloc(...); ...
    // incorrect_type: ...`). C allows it, the local holding no value at the label; C++ makes it ill-formed ([stmt.dcl]
    // 3), as kpp does ("the goto to incorrect_type skips the initialization of a variable in scope at the label"). The
    // local's declaration is written as a declaration and an assignment, `SignalCallback *data; data = ...;`, which
    // the goto jumps past as C++ does past a scalar's without an initializer (kpp gives it zero, where C leaves it
    // indeterminate). A declaration of one local in a block (not a for's), whose initializer is no braces and whose
    // type is no array and has no const of its own; any other stays an error of kpp's. (run(): cSplitInitializations,
    // the local's name with the conversion's edits in it.)
    struct CSplitInitialization
    {
      uint32_t nameBegin, nameEnd, assign;
    };
    std::vector<CSplitInitialization> cSplitInitializations;
    void cGotosPastInitializations(Stmt* body)
    {
      struct Local
      {
        VariableDecl* v;
        uint32_t at, scopeEnd;
      };
      std::vector<Local> locals;
      std::map<uint32_t, std::vector<uint32_t>> labels, gotos; // by label: the offsets of its label, of its gotos
      std::function<void(Stmt*, uint32_t)> walk = [&](Stmt* s, uint32_t scopeEnd)
      {
        if (!s || s->token >= toks.size())
          return;
        switch (s->kind)
        {
          case NodeKind::BlockStmt:
          {
            auto* b = static_cast<BlockStmt*>(s);
            uint32_t end = b->endToken && b->endToken < toks.size() ? toks[b->endToken].offset : scopeEnd;
            for (Stmt* inner : b->stmts)
              walk(inner, end);
            break;
          }
          case NodeKind::DeclStmt:
          {
            auto* d = static_cast<DeclStmt*>(s);
            if (d->decls.size() == 1 && d->decls[0]->kind == NodeKind::VariableDecl)
            {
              auto* v = static_cast<VariableDecl*>(d->decls[0]);
              if (v->init && !(v->flags & (DF_Static | DF_Extern | DF_ThreadLocal | DF_Typedef)))
                locals.push_back({v, toks[s->token].offset, scopeEnd});
            }
            break;
          }
          case NodeKind::LabelStmt: labels[static_cast<LabelStmt*>(s)->label].push_back(toks[s->token].offset); break;
          case NodeKind::GotoStmt: gotos[static_cast<GotoStmt*>(s)->label].push_back(toks[s->token].offset); break;
          case NodeKind::IfStmt:
            walk(static_cast<IfStmt*>(s)->then, scopeEnd);
            walk(static_cast<IfStmt*>(s)->else_, scopeEnd);
            break;
          case NodeKind::ForStmt: walk(static_cast<ForStmt*>(s)->body, scopeEnd); break;
          case NodeKind::WhileStmt: walk(static_cast<WhileStmt*>(s)->body, scopeEnd); break;
          case NodeKind::DoStmt: walk(static_cast<DoStmt*>(s)->body, scopeEnd); break;
          case NodeKind::SwitchStmt: walk(static_cast<SwitchStmt*>(s)->body, scopeEnd); break;
          default: break;
        }
      };
      walk(body, uint32_t(text.size()));
      if (gotos.empty())
        return;
      for (const Local& local : locals)
      {
        bool skipped = false;
        for (const auto& [label, at] : labels)
        {
          auto jumps = gotos.find(label);
          if (at.size() != 1 || at[0] <= local.at || at[0] >= local.scopeEnd || jumps == gotos.end())
            continue;
          for (uint32_t from : jumps->second)
            skipped = skipped || from < local.at;
        }
        if (!skipped)
          continue;
        VariableDecl* v = local.v;
        Type* type = v->type;
        if (v->bracedInit || v->init->kind == NodeKind::BraceInitExpr || !type || type->kind == NodeKind::ConstType ||
            type->kind == NodeKind::ArrayType || v->name.empty() || v->name.last().symbol == UINT32_MAX)
          continue;
        uint32_t first = cFirstToken(v->init);
        if (first < 2 || first >= toks.size() || !toks[first - 1].is(P::Assign) ||
            toks[first - 2].getKind() != TokenKind::Identifier || spelling(first - 2) != symbols.name(v->name.last().symbol))
          continue;
        cSplitInitializations.push_back({toks[first - 2].offset, endOffset(first - 2), toks[first - 1].offset});
        counts.add("C locals a goto jumps past the initialization of declared, then assigned (C)");
      }
    }
    void cWalkStmt(Stmt* s, FunctionDecl* function)
    {
      if (!s)
        return;
      auto walkNode = [&](Node* n)
      {
        if (!n)
          return;
        if (n->kind == NodeKind::DeclStmt)
          cWalkStmt(static_cast<Stmt*>(n), function);
        else if (n->kind == NodeKind::VariableDecl)
          cWalkVariable(static_cast<Decl*>(n));
        else
          cWalkExpr(static_cast<Expr*>(n));
      };
      switch (s->kind)
      {
        case NodeKind::BlockStmt:
          for (Stmt* inner : static_cast<BlockStmt*>(s)->stmts)
            cWalkStmt(inner, function);
          break;
        case NodeKind::ExprStmt:
          cWalkExpr(static_cast<ExprStmt*>(s)->expr);
          cEnumerationStep(static_cast<ExprStmt*>(s)->expr);
          break;
        case NodeKind::DeclStmt:
          for (Decl* d : static_cast<DeclStmt*>(s)->decls)
            cWalkVariable(d);
          break;
        case NodeKind::IfStmt:
        {
          auto* i = static_cast<IfStmt*>(s);
          cWalkStmt(i->init, function);
          walkNode(i->cond);
          cWalkStmt(i->then, function);
          cWalkStmt(i->else_, function);
          break;
        }
        case NodeKind::ForStmt:
        {
          auto* f = static_cast<ForStmt*>(s);
          cWalkStmt(f->init, function);
          walkNode(f->cond);
          cWalkExpr(f->step);
          cEnumerationStep(f->step);
          cWalkStmt(f->body, function);
          break;
        }
        case NodeKind::WhileStmt:
          walkNode(static_cast<WhileStmt*>(s)->cond);
          cWalkStmt(static_cast<WhileStmt*>(s)->body, function);
          break;
        case NodeKind::DoStmt:
          cWalkStmt(static_cast<DoStmt*>(s)->body, function);
          cWalkExpr(static_cast<DoStmt*>(s)->cond);
          break;
        case NodeKind::SwitchStmt:
        {
          auto* sw = static_cast<SwitchStmt*>(s);
          cWalkStmt(sw->init, function);
          walkNode(sw->cond);
          cWalkStmt(sw->body, function);
          break;
        }
        case NodeKind::ReturnStmt:
        {
          Expr* value = static_cast<ReturnStmt*>(s)->value;
          cWalkExpr(value);
          if (function)
            cConvert(value, function->returnType);
          break;
        }
        default: break;
      }
    }
    // C: a function whose return type its declaration defines (curl's content_encoding.c: `static enum { GZIP_OK, GZIP_BAD,
    // GZIP_UNDERFLOW } check_gzip_header(...) { ... }`), which kpp does not allow, as C++ does not: the type's definition
    // a declaration of its own, then the function, its return type the type by name, an unnamed type named after the
    // function (`enum check_gzip_header_result`). The parser gives such a function the type's first token, and has it
    // right after the type in the declarations. A function C code of other files calls (one that is not static) and
    // other words before the type than `static` and `inline` are not done yet: they stay as C wrote them, which kpp's
    // parser rejects.
    void cSplitTypeFromFunction(Decl* type, Decl* d)
    {
      if (d->kind != NodeKind::FunctionDecl || type->token != d->token || d->token >= toks.size() ||
          !((type->kind == NodeKind::EnumDecl && static_cast<EnumDecl*>(type)->isDefinition) ||
            (type->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(type)->isDefinition)))
        return;
      auto* f = static_cast<FunctionDecl*>(d);
      std::string function = cDeclName(f), typeName = cDeclName(type);
      if (function.empty() || !(d->flags & DF_Static) || !cPrivate || !cPrivate->count(function))
        return;
      uint32_t start = declStart(d);
      while (start < text.size() && (text[start] == ' ' || text[start] == '\t'))
        ++start;
      uint32_t keyword = d->token, first = keyword;
      while (first > 0 && toks[first - 1].offset >= start)
        --first;
      bool isInline = false;
      for (uint32_t k = first; k < keyword; ++k)
        if (toks[k].is(Kw::inline_))
          isInline = true;
        else if (!toks[k].is(Kw::static_))
          return;
      uint32_t close = keyword;
      for (int depth = 0; close < toks.size(); ++close)
        if (toks[close].is(P::LBrace))
          ++depth;
        else if (toks[close].is(P::RBrace) && --depth == 0)
          break;
      if (close >= toks.size())
        return;
      bool typePrivate = cPrivate->count(cWrittenTag(type, typeName, cRenamedTags)) > 0;
      bool unnamed = typeName.empty() || typeName.rfind("__anon", 0) == 0;
      if (unnamed)
      {
        // (a name no identifier of the file spells)
        std::set<std::string> spelled;
        for (uint32_t k = 0; k < toks.size(); ++k)
          if (toks[k].getKind() == TokenKind::Identifier)
            spelled.insert(std::string(spelling(k)));
        typeName = function + "_result";
        for (int n = 2; spelled.count(typeName); ++n)
          typeName = function + "_result" + std::to_string(n);
        insert(endOffset(keyword), " " + typeName);
      }
      // (written here, for both: cMakePrivate leaves the declaration's start alone)
      cPrivateAt.insert(start);
      replace(toks[first].offset, toks[keyword].offset - toks[first].offset, typePrivate ? "private " : "");
      insert(endOffset(close), ";\nprivate " + std::string(isInline ? "inline " : "") + std::string(spelling(keyword)) + " " +
                                   cWrittenTag(type, typeName, cRenamedTags));
      counts.add("C functions whose return type their declaration defines written after the type");
    }
    // C: GCC's packed attribute through a macro of it (CMacros::layoutAttributes) after a class definition's keyword or
    // its closing brace, where the class's members are data members, none a bit field or aligned: curl's smb.h, `struct
    // smb_header { ... } PACK;`, PACK being GCC's `__attribute__((packed))` and nothing for MSVC, whose #pragma pack(1)
    // packs the structs instead. The class is written [[packed]] as #pragma pack(1) writes it, which lays it out as the
    // attribute does (each member at alignment 1, the class's 1), and the macro's use as nothing, so that the platforms'
    // texts are one. A class with a bit field (GCC's rules put each at the next free bit, [[packed]] keeps MSVC's units),
    // an aligned member or a class of its own keeps the attribute, written at the macro's use (convertBlanked).
    void cCollectMacroPacked(Span<Decl*> decls)
    {
      if (!preprocessed || preprocessed->blanked.empty())
        return;
      auto packedUseIn = [&](uint32_t from, uint32_t to) -> const Preprocessed::Blank*
      {
        for (const Preprocessed::Blank& b : preprocessed->blanked)
          if (b.offset >= from && b.offset + b.length <= to &&
              (b.replacement == "__attribute__((packed))" || b.replacement == "__attribute__((__packed__))"))
            return &b;
        return nullptr;
      };
      for (Decl* d : decls)
      {
        if (d->kind == NodeKind::NamespaceDecl)
          cCollectMacroPacked(static_cast<NamespaceDecl*>(d)->decls);
        if (d->kind != NodeKind::ClassDecl)
          continue;
        auto* c = static_cast<ClassDecl*>(d);
        cCollectMacroPacked(c->members);
        if (!c->isDefinition || c->token + 1 >= toks.size() || !(toks[c->token].is(Kw::struct_) || toks[c->token].is(Kw::union_)))
          continue;
        uint32_t open = c->token;
        while (open < toks.size() && !toks[open].is(P::LBrace) && !toks[open].is(P::Semi))
          ++open;
        uint32_t close = open < toks.size() && toks[open].is(P::LBrace) ? closingBrace(open) : 0;
        if (!close || close + 1 >= toks.size())
          continue;
        const Preprocessed::Blank* use = packedUseIn(endOffset(c->token), toks[c->token + 1].offset);
        if (!use)
          use = packedUseIn(endOffset(close), toks[close + 1].offset);
        if (!use || std::any_of(c->members.begin(), c->members.end(), [](Decl* m)
                                {
                                  return m->kind == NodeKind::ClassDecl ||
                                         (m->kind == NodeKind::VariableDecl &&
                                          (static_cast<VariableDecl*>(m)->bitfield || static_cast<VariableDecl*>(m)->alignment));
                                }))
          continue;
        cMacroPacked.insert(c);
        cMacroPackedUses.insert(use->offset);
      }
    }
    // C: a use of an enumerator of an enumeration defined in a struct (cStructEnumerators) outside it is written
    // qualified by the struct's name, `TRNSPRT_TCP` as `connectdata::TRNSPRT_TCP`: C declares the enumerators in the
    // file's scope, kpp in the struct's. The text of the structs this file defines keeps them as they are (an
    // enumeration's own), and so does a local or a member of the name, which C finds first too.
    void cQualifyStructEnumerators(Span<Decl*> decls)
    {
      if (!cStructEnumerators || cStructEnumerators->empty())
        return;
      std::vector<std::pair<uint32_t, uint32_t>> classes;
      for (Decl* d : decls)
        if (d->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(d)->isDefinition && d->token < toks.size())
        {
          uint32_t open = d->token;
          while (open < toks.size() && !toks[open].is(P::LBrace) && !toks[open].is(P::Semi))
            ++open;
          if (uint32_t close = open < toks.size() && toks[open].is(P::LBrace) ? closingBrace(open) : 0)
            classes.push_back({toks[d->token].offset, endOffset(close)});
        }
      for (uint32_t i = 0; i < toks.size(); ++i)
      {
        if (toks[i].getKind() != TokenKind::Identifier ||
            (i > 0 && (toks[i - 1].is(P::Dot) || toks[i - 1].is(P::Arrow) || toks[i - 1].is(P::ColonColon))))
          continue;
        uint32_t at = toks[i].offset;
        std::string qualifier = cStructEnumeratorQualifier(std::string(spelling(i)), at);
        if (qualifier.empty() ||
            std::any_of(classes.begin(), classes.end(), [&](std::pair<uint32_t, uint32_t> c) { return c.first <= at && at < c.second; }))
          continue;
        insert(at, qualifier);
        counts.add("C enumerators of a struct's enumeration written qualified by it");
      }
    }
    // The qualifier a use at offset at writes before an enumerator of an enumeration defined in a struct
    // (cStructEnumerators), `connectdata::`, or none: for another name, or where a local or a member of the name is closer.
    std::string cStructEnumeratorQualifier(const std::string& enumerator, uint32_t at) const
    {
      if (!cStructEnumerators)
        return "";
      auto qualifier = cStructEnumerators->find(enumerator);
      if (qualifier == cStructEnumerators->end() || declaredCloser(qualifier->first, at))
        return "";
      // (a struct each driver defines by this file's driver's name for it: x11_SDL_WindowData::X11_SIZE_MOVE_EVENTS_DISABLE)
      auto driver = cDriverTags ? cDriverTags->find(qualifier->second) : std::map<std::string, CDriverTag>::const_iterator();
      return (cDriverTags && driver != cDriverTags->end() ? driver->second.renamed : qualifier->second) + "::";
    }
    // C: whether a class's or an enumeration's name is one the code writes, a tag or the name of the typedef an unnamed
    // one takes (`typedef struct { ... } name;`), not the parser's name of an unnamed one (`struct { ... } *slots;`).
    static bool cHasTag(const QualifiedName& name, const SymbolTable& symbols)
    {
      return !name.empty() && name.last().symbol != UINT32_MAX && symbols.name(name.last().symbol).rfind("__anon", 0) != 0;
    }
    // (a class's or an enumeration's name)
    static const QualifiedName& cTagOf(const Decl* d)
    {
      return d->kind == NodeKind::EnumDecl ? static_cast<const EnumDecl*>(d)->name : static_cast<const ClassDecl*>(d)->name;
    }
    // C: the definitions in a struct or a union that C declares in the scope around the outermost one, which kpp, as C++,
    // scopes to the class they are in: a struct's, a union's and an enumeration's with a tag, in the class or in a class
    // inside it, and an unnamed enumeration's in an unnamed class (one in a class with a name is that class's,
    // cStructEnumerators). The innermost first. cHoistNestedDefinitions writes them before the outermost one.
    static void cNestedFileScope(const ClassDecl* c, const SymbolTable& symbols, std::vector<Decl*>& out)
    {
      bool named = cHasTag(c->name, symbols);
      for (Decl* m : c->members)
        if (m->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(m)->isDefinition)
        {
          cNestedFileScope(static_cast<ClassDecl*>(m), symbols, out);
          if (cHasTag(static_cast<ClassDecl*>(m)->name, symbols))
            out.push_back(m);
        }
        else if (m->kind == NodeKind::EnumDecl && static_cast<EnumDecl*>(m)->isDefinition &&
                 !static_cast<EnumDecl*>(m)->isClass && (!named || cHasTag(cTagOf(m), symbols)))
          out.push_back(m);
    }
    // C: a struct, a union or an enumeration that C declares in the file's scope from inside a struct or a union there
    // (cNestedFileScope), written before the outermost one's declaration (before the comment lines on it), `private` as
    // that one, with its name in its place: `struct hwdata_hat { int axis[2]; } *hats;` in SDL3's struct joystick_hwdata
    // is `struct hwdata_hat *hats;` there, after `struct hwdata_hat { int axis[2]; };`, which its functions name too
    // (`struct hwdata_hat *the_hat;`), as C lets them, and an unnamed enumeration's member has its first enumerator's
    // type, `decltype(EVDEV_TOUCH_SLOTDELTA_NONE) delta;`. Once every other edit is known: the innermost first, each one
    // replacement, which cancels the edits inside it, and then the outermost one's. Not where an edit crosses where one
    // of them begins or ends: a todo, and the definitions stay where they are.
    template <typename Order>
    void cHoistNestedDefinitions(Order byOffset)
    {
      auto lineStart = [&](uint32_t at)
      {
        while (at > 0 && text[at - 1] != '\n')
          --at;
        return at;
      };
      // (the spaces before at on its line, when nothing else is)
      auto indentation = [&](uint32_t at)
      {
        uint32_t start = lineStart(at);
        std::string_view before = text.substr(start, at - start);
        return before.find_first_not_of(" \t") == std::string_view::npos ? std::string(before) : std::string();
      };
      auto crossed = [&](uint32_t at)
      {
        return std::any_of(edits.begin(), edits.end(), [&](const Edit& e) { return e.offset < at && at < e.offset + e.length; });
      };
      auto openBrace = [&](Decl* d)
      {
        uint32_t open = d->token;
        while (open < toks.size() && !toks[open].is(P::LBrace) && !toks[open].is(P::Semi))
          ++open;
        return open < toks.size() && toks[open].is(P::LBrace) ? open : 0;
      };
      for (Decl* d : in.parsed->decls)
      {
        if (d->kind != NodeKind::ClassDecl || !static_cast<ClassDecl*>(d)->isDefinition || d->token >= toks.size())
          continue;
        std::vector<Decl*> nested;
        cNestedFileScope(static_cast<ClassDecl*>(d), symbols, nested);
        uint32_t open = openBrace(d), close = open ? closingBrace(open) : 0;
        if (nested.empty() || !close)
          continue;
        uint32_t begin = declStart(d);
        // (one the conversion removes, with what it defines)
        if (std::any_of(edits.begin(), edits.end(), [&](const Edit& e)
                        { return e.length && e.offset <= toks[d->token].offset && e.offset + e.length >= endOffset(close); }))
          continue;
        while (begin < text.size() && (text[begin] == ' ' || text[begin] == '\t'))
          ++begin;
        uint32_t end = endOffset(close);
        // (the comment lines right above it are its: the definitions go before them)
        uint32_t from = begin;
        for (uint32_t line = lineStart(begin); line > 0 && indentation(from).size() == from - lineStart(from);)
        {
          uint32_t previous = lineStart(line - 1);
          std::string_view words = text.substr(previous, line - 1 - previous);
          size_t first = words.find_first_not_of(" \t\r");
          if (first == std::string_view::npos)
            break;
          size_t last = words.find_last_not_of(" \t\r");
          if (words.compare(first, 2, "//") == 0)
            from = previous + uint32_t(first);
          else if (last >= 1 && words.compare(last - 1, 2, "*/") == 0)
          {
            // (a /* comment */ that begins a line, on this line or above)
            size_t opening = text.rfind("/*", previous + last - 1);
            if (opening == std::string_view::npos ||
                indentation(uint32_t(opening)).size() != opening - lineStart(uint32_t(opening)))
              break;
            from = uint32_t(opening);
          }
          else
            break;
          line = lineStart(from);
        }
        std::vector<std::pair<uint32_t, uint32_t>> ranges;
        std::vector<std::string> stubs;
        bool fits = !crossed(from) && !crossed(end);
        for (Decl* n : nested)
        {
          uint32_t nOpen = openBrace(n), nClose = nOpen ? closingBrace(nOpen) : 0;
          std::string stub;
          if (n->kind == NodeKind::EnumDecl && !cHasTag(cTagOf(n), symbols))
          {
            // (an unnamed enumeration's type: its first enumerator's)
            Span<Decl*> enumerators = static_cast<EnumDecl*>(n)->enumerators;
            if (uint32_t first = enumerators.empty() ? UINT32_MAX : enumerators[0]->token; first < toks.size())
              stub = "decltype(" + applyEdits(edits, toks[first].offset, endOffset(first), true) + ")";
          }
          else
          {
            // (the keyword and the tag, as the conversion writes the tag: cRenameTags' `struct Curl_ssl_struct`)
            std::string tag(symbols.name(cTagOf(n).last().symbol));
            for (uint32_t k = n->token + 1; k < nOpen; ++k)
              if (toks[k].getKind() == TokenKind::Identifier && spelling(k) == tag)
              {
                stub = std::string(spelling(n->token)) + " " + applyEdits(edits, toks[k].offset, endOffset(k), true);
                break;
              }
          }
          // (with GCC's attributes after its closing brace, which are the class's: `} __attribute__((packed)) in;`)
          uint32_t nEnd = nClose ? endOffset(nClose) : 0;
          for (uint32_t at = nEnd; nClose;)
          {
            while (at < text.size() && isspace((unsigned char)text[at]))
              ++at;
            size_t word = text.compare(at, 13, "__attribute__") == 0 ? 13 : text.compare(at, 11, "__attribute") == 0 ? 11 : 0;
            uint32_t paren = uint32_t(at + word);
            while (word && paren < text.size() && isspace((unsigned char)text[paren]))
              ++paren;
            if (!word || paren >= text.size() || text[paren] != '(')
              break;
            int depth = 0;
            for (at = paren; at < text.size(); ++at)
              if (text[at] == '(')
                ++depth;
              else if (text[at] == ')' && --depth == 0)
                break;
            nEnd = at = std::min<uint32_t>(at + 1, uint32_t(text.size()));
          }
          if (!nClose || stub.empty() || crossed(toks[n->token].offset) || crossed(nEnd))
            fits = false;
          ranges.push_back({toks[n->token].offset, nEnd});
          stubs.push_back(stub);
        }
        if (!fits)
        {
          todo(begin, "a struct, a union or an enumeration defined in this struct is not written at file scope, where C "
                      "declares it");
          continue;
        }
        std::string column = indentation(begin), written;
        for (size_t k = 0; k < nested.size(); ++k)
        {
          auto [nb, ne] = ranges[k];
          std::string definition = applyEdits(edits, nb, ne);
          edits.push_back({nb, ne - nb, stubs[k]});
          std::stable_sort(edits.begin(), edits.end(), byOffset);
          // (its lines as far in from the outermost one's as from its own first line)
          std::string own = indentation(nb);
          size_t shift = own.size() > column.size() ? own.size() - column.size() : 0;
          for (size_t p = definition.find('\n'); shift && p != std::string::npos; p = definition.find('\n', p + 1))
          {
            size_t spaces = 0;
            while (spaces < shift && p + 1 + spaces < definition.size() &&
                   (definition[p + 1 + spaces] == ' ' || definition[p + 1 + spaces] == '\t'))
              ++spaces;
            definition.erase(p + 1, spaces);
          }
          written += (cPrivateAt.count(begin) ? "private " : "") + definition + ";\n\n" + column;
          counts.add("C structs, unions and enumerations defined in a struct written at file scope");
        }
        edits.push_back({from, end - from, written + applyEdits(edits, from, end)});
        std::stable_sort(edits.begin(), edits.end(), byOffset);
      }
    }
    // An enumeration's type as a cast writes it (cIntegerToEnumeration): an unnamed one's is its first enumerator's
    // type, `decltype(KIND_X)`, qualified as a use of it is (cStructEnumeratorQualifier: `decltype(holder::KIND_X)`), as
    // the parser's name of it (`__anon2c9a07e4_3`) is none the program has.
    std::string cEnumerationSpelling(Type* target, const EnumDecl* to, uint32_t at) const
    {
      std::string spelled = cSpelling(target);
      if (spelled.rfind("__anon", 0) != 0 || to->enumerators.empty() || to->enumerators[0]->kind != NodeKind::EnumeratorDecl)
        return spelled;
      std::string first(symbols.name(static_cast<EnumeratorDecl*>(to->enumerators[0])->name));
      return "decltype(" + cStructEnumeratorQualifier(first, at) + first + (lookupKeyword(first) != UINT32_MAX ? "_" : "") + ")";
    }
    // C: a tag that a variable or a function of the library also names (cRenamedTags), written with its keyword after
    // it wherever the keyword names it: vtls.h's `struct Curl_ssl` is `struct Curl_ssl_struct`, beside its variable
    // Curl_ssl, as C keeps the two apart and kpp has one name for both.
    void cRenameTags()
    {
      if (!cRenamedTags || cRenamedTags->empty())
        return;
      for (uint32_t i = 0; i + 1 < toks.size(); ++i)
        if ((toks[i].is(Kw::struct_) || toks[i].is(Kw::union_) || toks[i].is(Kw::enum_)) && toks[i + 1].getKind() == TokenKind::Identifier &&
            cRenamedTags->count(std::string(spelling(i + 1))))
        {
          insert(endOffset(i + 1), "_" + std::string(spelling(i)));
          counts.add("C tags another name of the library has too written with their keyword");
        }
    }
    // A parenthesized declarator name in a function-like macro's expansion outside function bodies (libpng's
    // `PNG_FUNCTION(void, (PNGCBAPI png_safe_error), (...), PNG_NORETURN)` and its PNG_INTERNAL_CALLBACK declarations,
    // `void (png_safe_error) (...)` once the calling convention is written out as nothing): the name alone, as
    // convertTokens writes one outside a macro. After a name, a type's word or `*`, as there, and before a parameter list.
    // In C++ also after `&`, `&&` and a template's `>`, and an operator's name: Eigen writes its functions' names in
    // parentheses so that a function-like macro of the name does not expand (GlobalFunctions.h's `inline const
    // Eigen::CwiseUnaryOp<...>(NAME)(const Eigen::ArrayBase<Derived>& x)`, EIGEN_MAKE_CWISE_BINARY_OP's `(METHOD)(` with
    // METHOD `operator-`), which kpp's grammar reads as a call; until 2026-12-13 they stayed, 140 parse errors in Eigen's
    // classes. In C++ only where the expansion declares, its top level: outside its braces (a body's `return (f)(x);`)
    // and parentheses, and not in a declaration's initializer, after its `=` (`auto v = Box<T>(f)(x);`, a call).
    std::string unwrapDeclaratorNamesIn(const std::string& expansion)
    {
      static const std::set<std::string_view> typeWords = {"void", "char", "short", "int", "long", "float", "double", "signed",
                                                           "unsigned", "const", "volatile", "_Bool"};
      static const std::set<std::string_view> cppTypeWords = {"bool", "auto", "wchar_t", "char8_t", "char16_t", "char32_t"};
      bool cpp = !in.c;
      std::string out;
      bool declaratorBefore = false; // (the last token was a name, a type's word or `*`; in C++ also `&`, `&&` or `>`)
      // (C++: the braces and parentheses around, the `<...>` of a template's head, and whether an `=` of the declaration
      // came: what is unwrapped is at the top level, outside these)
      int braces = 0, parens = 0, templateHead = 0;
      bool initializer = false, templateNext = false;
      std::string_view lastWord;
      auto skipSpace = [&](size_t k)
      {
        while (k < expansion.size() && isspace((unsigned char)expansion[k]))
          ++k;
        return k;
      };
      // C++: an operator's name from k, after `operator` (`operator-`, `operator==`, `operator()`, `operator[]`): its end, or k
      auto operatorEnd = [&](size_t k)
      {
        k = skipSpace(k);
        if (expansion.compare(k, 2, "()") == 0 || expansion.compare(k, 2, "[]") == 0)
          return k + 2;
        size_t e = k;
        while (e < expansion.size() && strchr("+-*/%^&|~!=<>,", expansion[e]) && expansion[e] != '\0')
          ++e;
        return e;
      };
      for (size_t i = 0; i < expansion.size();)
      {
        char ch = expansion[i];
        if (ch == '"' || (ch == '\'' && !(cpp && isDigitSeparator(expansion, i))))
        {
          size_t end = i + 1;
          while (end < expansion.size() && expansion[end] != ch)
            end += expansion[end] == '\\' ? 2 : 1;
          end = std::min(end + 1, expansion.size());
          out.append(expansion, i, end - i);
          i = end;
          declaratorBefore = false;
          continue;
        }
        if (ch == '/' && i + 1 < expansion.size() && (expansion[i + 1] == '*' || expansion[i + 1] == '/'))
        {
          size_t end = expansion[i + 1] == '*' ? expansion.find("*/", i + 2) : expansion.find('\n', i + 2);
          end = end == std::string::npos ? expansion.size() : end + (expansion[i + 1] == '*' ? 2 : 0);
          out.append(expansion, i, end - i);
          i = end;
          continue;
        }
        if (isalpha((unsigned char)ch) || ch == '_')
        {
          size_t end = i;
          while (end < expansion.size() && isIdentChar(expansion[end]))
            ++end;
          std::string_view word(expansion.data() + i, end - i);
          declaratorBefore = typeWords.count(word) || (cpp && cppTypeWords.count(word)) || lookupKeyword(word) == UINT32_MAX;
          templateNext = cpp && word == "template";
          lastWord = word;
          out.append(word);
          i = end;
          continue;
        }
        if (ch == '(' && declaratorBefore && (!cpp || (braces == 0 && parens == 0 && templateHead == 0 && !initializer)))
        {
          size_t name = skipSpace(i + 1), nameEnd = name;
          while (nameEnd < expansion.size() && isIdentChar(expansion[nameEnd]))
            ++nameEnd;
          if (cpp && expansion.compare(name, nameEnd - name, "operator") == 0 && nameEnd - name == 8)
            if (size_t e = operatorEnd(nameEnd); e > skipSpace(nameEnd))
              nameEnd = e;
          size_t close = skipSpace(nameEnd);
          if (nameEnd > name && !isdigit((unsigned char)expansion[name]) && close < expansion.size() && expansion[close] == ')')
            if (size_t open = skipSpace(close + 1); open < expansion.size() && expansion[open] == '(')
            {
              if (!out.empty() && (isIdentChar(out.back()) || out.back() == '>'))
                out += ' ';
              out.append(expansion, name, nameEnd - name);
              counts.add("parenthesized declarator names unwrapped");
              i = close + 1;
              declaratorBefore = false;
              continue;
            }
        }
        if (cpp)
        {
          // (an `=` alone, not one of `==`, `<=`, `+=` ..., nor an operator's name: `operator=`)
          bool alone = ch == '=' && (i + 1 == expansion.size() || expansion[i + 1] != '=') &&
                       (i == 0 || !strchr("=!<>+-*/%&|^", expansion[i - 1])) && lastWord != "operator";
          if (ch == '{')
            ++braces;
          else if (ch == '}' && braces > 0 && --braces == 0)
            initializer = false; // (a body's end: the next declaration)
          else if (ch == '(')
            ++parens;
          else if (ch == ')' && parens > 0)
            --parens;
          else if (ch == '<' && (templateNext || templateHead > 0))
            ++templateHead;
          else if (ch == '>' && templateHead > 0)
            --templateHead;
          else if (alone && braces == 0 && parens == 0 && templateHead == 0)
            initializer = true;
          else if ((ch == ';' || ch == ',') && braces == 0 && parens == 0 && templateHead == 0)
            initializer = false;
          if (!isspace((unsigned char)ch))
          {
            templateNext = false;
            lastWord = {};
          }
        }
        if (!isspace((unsigned char)ch))
          declaratorBefore = ch == '*' || (cpp && (ch == '&' || ch == '>'));
        out += ch;
        ++i;
      }
      return out;
    }
    // The same in a macro's body written out at a use (curl's sigpipe.h: `#define SIGPIPE_VARIABLE(x) struct
    // sigpipe_ignore x`, beside its function sigpipe_ignore), whose words are the #define's, not the use's tokens that
    // cRenameTags goes through. An argument's tag, renamed there already, has a name no tag has.
    std::string cRenameTagsIn(const std::string& expansion)
    {
      if (!cRenamedTags || cRenamedTags->empty())
        return expansion;
      std::string out;
      std::string keyword; // (the last word, when it is struct, union or enum and only white space followed it)
      for (size_t i = 0; i < expansion.size();)
      {
        char ch = expansion[i];
        if (size_t end = commentEnd(expansion, i); end != std::string::npos)
        {
          out.append(expansion, i, end - i); // (a comment as written, white space between a keyword and its tag)
          i = end;
          continue;
        }
        if (ch == '"' || (ch == '\'' && !isDigitSeparator(expansion, i)))
        {
          size_t end = i + 1;
          while (end < expansion.size() && expansion[end] != ch)
            end += expansion[end] == '\\' ? 2 : 1;
          end = std::min(end + 1, expansion.size());
          out.append(expansion, i, end - i);
          i = end;
          keyword.clear();
          continue;
        }
        if (!(isalpha((unsigned char)ch) || ch == '_'))
        {
          out += ch;
          ++i;
          if (!isspace((unsigned char)ch))
            keyword.clear();
          continue;
        }
        size_t end = i;
        while (end < expansion.size() && isIdentChar(expansion[end]))
          ++end;
        std::string word = expansion.substr(i, end - i);
        out += word;
        if (!keyword.empty() && cRenamedTags->count(word))
        {
          out += "_" + keyword;
          counts.add("C tags another name of the library has too written with their keyword");
        }
        keyword = word == "struct" || word == "union" || word == "enum" ? word : std::string();
        i = end;
      }
      return out;
    }
    // This file's names that another file declares too (C's cStaticRenames, and the aliases, fileAliasRenames, renamed with
    // the file's name wherever its code names them) in a macro's expansion written out at offset, which no token of the
    // file's is: OpenSSL's decode_der2key.c and decode_msblob2key.c each `typedef void free_key_fn(void *);`, and
    // decode_der2key.c's `#define dh_free (free_key_fn *)DH_free`, which MAKE_DECODER's expansion names, kept
    // `free_key_fn`, "not declared" (69 errors of kpp's check of OpenSSL's conversion). In C++ the aliases: Blender's
    // mallocn_guarded_impl.cc and mallocn_lockfree_impl.cc each define MemHead and MemHeadAligned, and their MEMNEXT and
    // MEMHEAD_ALIGN_PADDING name them (until 2026-12-14 only C's expansions were renamed: "'MemHead' is not declared", 33
    // errors of kpp's check of Blender's conversion). Not a member's name, after `.` or `->`, as the code's tokens, nor an
    // alias a scope around offset declares again (fileAliasHiddenAt), but one behind its namespace's name (fileAliasRenamedIn).
    // And in C an enumerator of an enumeration in a
    // struct, qualified by the struct's name as the code's uses are (cQualifyStructEnumerators): ec_local.h's SETPRECOMP
    // pastes `PCT_##type`, PCT_ec of struct ec_group_st's `enum { PCT_none, ..., PCT_ec } pre_comp_type;`, and
    // ssl_local.h's SSL_IS_FIRST_HANDSHAKE names SSL_HRR_PENDING, "not declared" in kpp.
    std::string fileRenamesIn(const std::string& expansion, uint32_t offset)
    {
      if ((!in.c || !cStaticRenames || cStaticRenames->empty()) && fileAliasRenames.empty() &&
          (!in.c || !cStructEnumerators || cStructEnumerators->empty()))
        return expansion;
      std::string out;
      out.reserve(expansion.size());
      bool member = false; // (the last token was `.`, `->` or `::`)
      // The namespace's name that the last tokens are, `a::b`, "" for none, and whether a `::` behind it, or behind no name
      // (the global one's), was the last; none where what is before the `::` is no plain name (`Holder<int>::`).
      std::string names;
      std::optional<std::string> qualifier;
      char before = 0;
      for (size_t i = 0; i < expansion.size();)
      {
        char ch = expansion[i];
        // (a comment as written: its words are no names, and a quote in it opens no literal, which took the code after it
        // for a literal, its names not renamed, and a literal after it for code, its words renamed)
        if (size_t end = commentEnd(expansion, i); end != std::string::npos)
        {
          out.append(expansion, i, end - i);
          i = end;
          continue;
        }
        if (ch == '"' || (ch == '\'' && !isDigitSeparator(expansion, i)))
        {
          size_t end = i + 1;
          while (end < expansion.size() && expansion[end] != ch)
            end += expansion[end] == '\\' ? 2 : 1;
          end = std::min(end + 1, expansion.size());
          out.append(expansion, i, end - i);
          i = end;
          member = false;
          names.clear();
          before = ch;
          continue;
        }
        if (isdigit((unsigned char)ch))
        {
          size_t end = i; // (a number's letters, `0x1fUL`, are no name)
          while (end < expansion.size() && (isIdentChar(expansion[end]) || expansion[end] == '.'))
            ++end;
          out.append(expansion, i, end - i);
          i = end;
          member = false;
          names.clear();
          before = '0';
          continue;
        }
        if (!(isalpha((unsigned char)ch) || ch == '_'))
        {
          out += ch;
          const bool colons = ch == ':' && i > 0 && expansion[i - 1] == ':';
          if (ch == '.' || (ch == '>' && i > 0 && expansion[i - 1] == '-') || colons)
            member = true;
          else if (!isspace((unsigned char)ch))
            member = false;
          if (colons)
            qualifier = names.empty() && (before == '>' || before == ')') ? std::optional<std::string>() : names;
          else if (!isspace((unsigned char)ch) && !(ch == ':' && i + 1 < expansion.size() && expansion[i + 1] == ':'))
          {
            names.clear();
            before = ch;
          }
          ++i;
          continue;
        }
        size_t end = i;
        while (end < expansion.size() && isIdentChar(expansion[end]))
          ++end;
        std::string word = expansion.substr(i, end - i);
        const std::string* renamed = nullptr;
        if (!member && in.c && cStaticRenames)
          if (auto found = cStaticRenames->find(word); found != cStaticRenames->end())
            renamed = &found->second;
        if (!member && !renamed)
          if (auto found = fileAliasRenames.find(word); found != fileAliasRenames.end() && !fileAliasHiddenAt(word, offset))
            renamed = &found->second;
        const bool behind = i >= 2 && member && out.find_last_not_of(" \t\n") != std::string::npos && out[out.find_last_not_of(" \t\n")] == ':';
        if (behind && qualifier)
          renamed = fileAliasRenamedIn(*qualifier, word, offset);
        names = behind ? (qualifier ? *qualifier + "::" + word : std::string()) : lookupKeyword(word) == UINT32_MAX ? word : std::string();
        before = behind && !qualifier ? '>' : 'a';
        std::string qualifier = member || renamed || !in.c ? std::string() : cStructEnumeratorQualifier(word, offset);
        if (renamed)
        {
          out += *renamed;
          counts.add(in.c ? "C statics and aliases another file declares too renamed with their file's name in macros' expansions"
                          : "aliases another file declares too renamed with their file's name in macros' expansions and types written again");
        }
        else if (!qualifier.empty())
        {
          out += qualifier + word;
          counts.add("C enumerators of a struct's enumeration written qualified by it in macros' expansions");
        }
        else
          out += word;
        member = false;
        i = end;
      }
      return out;
    }
    // C: a static's tentative definition, one without an initializer, that the file defines again after it with one:
    // provider_core.c's `static const OSSL_DISPATCH *core_dispatch; /* Define further down */`, and its `static const
    // OSSL_DISPATCH *core_dispatch = core_dispatch_;` after the table. One declaration in kpp, whose top-level names need
    // none before their uses, where two were "declared twice": the first goes, to its `;`. Not one declarator of several.
    bool cRemoveTentativeStatic(Decl* d, Span<Decl*> decls)
    {
      auto* v = d->kind == NodeKind::VariableDecl ? static_cast<VariableDecl*>(d) : nullptr;
      if (!v || !(d->flags & DF_Static) || (d->flags & (DF_Typedef | DF_Extern | DF_ExternC)) || v->init ||
          v->name.parts.size() != 1 || v->name.last().symbol == UINT32_MAX || d->token >= toks.size())
        return false;
      bool after = false, definedLater = false;
      uint32_t start = declStart(d);
      for (Decl* other : decls)
      {
        if (other == d)
        {
          after = true;
          continue;
        }
        if (other->kind == NodeKind::VariableDecl && declStart(other) == start)
          return false; // (`static int a, b;`)
        auto* w = other->kind == NodeKind::VariableDecl ? static_cast<VariableDecl*>(other) : nullptr;
        if (after && w && w->init && (other->flags & DF_Static) && w->name.parts.size() == 1 &&
            w->name.last().symbol == v->name.last().symbol)
          definedLater = true;
      }
      if (!definedLater)
        return false;
      uint32_t semi = d->token;
      for (int depth = 0; semi < toks.size(); ++semi)
        if (toks[semi].is(P::LParen) || toks[semi].is(P::LBrace) || toks[semi].is(P::LBracket))
          ++depth;
        else if (toks[semi].is(P::RParen) || toks[semi].is(P::RBrace) || toks[semi].is(P::RBracket))
          --depth;
        else if (depth == 0 && toks[semi].is(P::Semi))
          break;
      if (semi >= toks.size())
        return false;
      uint32_t end = endOffset(semi);
      while (end < text.size() && (text[end] == ' ' || text[end] == '\t'))
        ++end; // (and the spaces after it, before a comment that stays)
      remove(start, end - start);
      counts.add("C statics' tentative definitions that the file defines later with an initializer: removed");
      return true;
    }
    void convertC(Span<Decl*> decls)
    {
      for (size_t i = 1; i < decls.size(); ++i)
        cSplitTypeFromFunction(decls[i - 1], decls[i]);
      cVariablesOf(nullptr, decls, cFileVariables);
      if (cInterfaceText)
      {
        // The header imports itself: its interface is the C import's, one entity for the program
        // (the game imports fontstash.h; its FONSparams, FONSflags and prototypes were declared twice).
        importC(in.path.filename().string());
        counts.add("C headers given alone that stay C imports: importing themselves");
      }
      for (Decl* d : decls)
      {
        // A function's declaration through its type's alias, which convertDecls removes (functionDeclaredByType): no
        // `private` and no C linkage is written on it (`static k_handler_fn k_self;` was `private ;`, and `counted_fn
        // fifth;` without static `extern "C"  = {};`)
        if (functionDeclaredByType(d, decls))
          continue;
        if (cRemoveTentativeStatic(d, decls))
          continue;
        if (cInterfaceText && !(d->kind == NodeKind::FunctionDecl && static_cast<FunctionDecl*>(d)->body) && d->token < toks.size())
        {
          const Token& name = toks[d->token];
          if (name.offset + name.length <= cInterfaceText->size() &&
              cInterfaceText->compare(name.offset, name.length, text.substr(name.offset, name.length)) == 0)
          {
            // The whole declaration, to its `;`: `typedef struct { ... } stbtt__buf;`'s name and the
            // `;` after an enum's braces too.
            uint32_t start = declStart(d), k = declFirstToken(d);
            while (k > 0 && toks[k - 1].offset >= start)
              --k;
            int depth = 0;
            for (; k < toks.size(); ++k)
            {
              if (toks[k].is(P::LBrace))
                ++depth;
              else if (toks[k].is(P::RBrace))
                --depth;
              else if (toks[k].is(P::Semi) && depth == 0)
                break;
            }
            uint32_t end = k < toks.size() ? endOffset(k) : endOffset(toks.size() - 1);
            remove(start, lineEndAfter(end) - start);
            counts.add("C declarations the header's import gives removed");
            continue;
          }
        }
        cMakePrivate(d);
        if (d->kind == NodeKind::FunctionDecl && static_cast<FunctionDecl*>(d)->body)
        {
          cVariablesOf(static_cast<FunctionDecl*>(d), {}, cFunctionVariables);
          cWalkStmt(static_cast<FunctionDecl*>(d)->body, static_cast<FunctionDecl*>(d));
          cFunctionVariables.clear();
          cGotosPastInitializations(static_cast<FunctionDecl*>(d)->body);
          // A function C code calls by its name (vorbis calls ogg's): C linkage, as every function
          // a C file defines without static has. (Its own flags may say C already: the resolver
          // gives it the linkage of the header's extern "C" declaration, which kpp imports.)
          bool written = d->token >= 2 && toks[d->token - 1].getKind() == TokenKind::String && toks[d->token - 2].is(Kw::extern_);
          // A function that takes or returns a struct by value, which no interface header of the
          // library declares (cover.c's COVER_computeEpochs): the converted files are its only
          // callers, and it keeps kpp's linkage. One an interface declares, a scoped library's too
          // (interface.txt), has C linkage, since C code calls it (sdl-mixer's decoder_vorbis.c calls
          // vorbisfile.h's ov_open_callbacks, which takes ov_callbacks by value): a C-callable function
          // defined in kpp takes and returns structs as its target's C does (interop/c_callable_structs_by_value).
          auto byValue = [&](Type* t)
          {
            t = cBare(t);
            return t && t->kind == NodeKind::NamedType && static_cast<NamedType*>(t)->resolved &&
                   static_cast<NamedType*>(t)->resolved->kind == NodeKind::ClassDecl;
          };
          auto* f = static_cast<FunctionDecl*>(d);
          bool structValue = byValue(f->returnType);
          for (Decl* param : f->params)
            structValue = structValue || (param->kind == NodeKind::ParamDecl && byValue(static_cast<ParamDecl*>(param)->type));
          if (structValue && !f->name.empty() && f->name.last().symbol != UINT32_MAX &&
              !(cInterfaceNames && cInterfaceNames->count(std::string(symbols.name(f->name.last().symbol)))) &&
              !(cScopeInterfaceNames && cScopeInterfaceNames->count(std::string(symbols.name(f->name.last().symbol)))))
          {
            counts.add("C functions passing structs by value the interface does not declare kept kpp's linkage");
            written = true;
          }
          // A function whose declaration names one of the library's private names (private-names.txt):
          // its C view, which the game imports, has the program's type of that name, another one
          // (stb_truetype's stbtt_PackFontRangesGatherRects takes its fallback's stbrp_rect, the
          // imported fontstash.h stb_rect_pack's), which C allows only across translation units: it
          // keeps kpp's linkage.
          if (cPrivate && cPrivate->count(cDeclName(d)) && !written)
          {
            counts.add("C functions kept to their file kept kpp's linkage");
            written = true;
          }
          if (cPrivateNames && !cPrivateNames->empty() && !written)
          {
            uint32_t k = declFirstToken(d);
            for (uint32_t start = declStart(d); k > 0 && toks[k - 1].offset >= start;)
              --k;
            for (; k < toks.size() && !toks[k].is(P::LBrace); ++k)
              if (toks[k].getKind() == TokenKind::Identifier && cPrivateNames->count(std::string(spelling(k))))
              {
                counts.add("C functions taking the library's private types kept kpp's linkage");
                written = true;
                cKppLinkage.push_back(cDeclName(d));
                break;
              }
          }
          // A C++ overload of an interface function (fontstash.h, which the game compiles as C++, defines
          // a fonsAddFontSdf of three parameters besides the interface's of four): C++'s linkage there,
          // kpp's here, as C has one function of a name.
          if (!f->name.empty() && f->name.last().symbol != UINT32_MAX && cInterfaceNames)
            if (auto declared = cInterfaceNames->find(std::string(symbols.name(f->name.last().symbol)));
                declared != cInterfaceNames->end() && !declared->second.count(f->params.size()) && !written)
            {
              counts.add("C++ overloads of the interface's functions kept kpp's linkage");
              written = true;
              cKppLinkage.push_back(cDeclName(d));
            }
          // The program's main (a C program's, or a library's test driver): kpp's linkage, as the
          // program's entry calls it and kpp has no extern "C" main.
          if (f->name.parts.size() == 1 && !f->parent && f->name.parts[0].symbol != UINT32_MAX &&
              (symbols.name(f->name.parts[0].symbol) == "main" || symbols.name(f->name.parts[0].symbol) == "wmain") && !written)
          {
            counts.add("main kept kpp's linkage");
            written = true;
          }
          if (!(d->flags & DF_Static) && !written && toks[d->token].is(Kw::extern_))
          {
            cReplace(toks[d->token].offset, toks[d->token].length, "extern \"C\""); // (`extern int f(...) {...}`, minizip's)
            counts.add("functions given C linkage (C)");
          }
          else if (!(d->flags & DF_Static) && !written)
          {
            cInsertBefore(toks[d->token].offset, "extern \"C\" ");
            counts.add("functions given C linkage (C)");
          }
        }
        else if (d->kind == NodeKind::VariableDecl)
        {
          cWalkVariable(d);
          cVariableLinkage(static_cast<VariableDecl*>(d));
        }
        else if (d->kind == NodeKind::NamespaceDecl)
          convertC(static_cast<NamespaceDecl*>(d)->decls);
      }
    }
    // A variable a C file defines without static (stb_image_write's stbi_write_png_compression_level,
    // which the game sets through the C header): C linkage, as functions get. A definition without
    // an initializer (C's tentative one, zero) gets `= {}`, since `extern "C" int x;` declares only.
    // (Declarations, `extern int x;`, keep theirs: they name the definition either way.)
    void cVariableLinkage(VariableDecl* v)
    {
      if (v->flags & (DF_Static | DF_Extern | DF_ExternC | DF_Typedef) || v->name.empty() || v->structuredBindings.size() ||
          (v->token >= 2 && toks[v->token - 1].getKind() == TokenKind::String && toks[v->token - 2].is(Kw::extern_)))
        return;
      uint32_t end = v->token;
      int depth = 0;
      bool several = false;
      for (; end < toks.size(); ++end)
      {
        if (toks[end].is(P::LParen) || toks[end].is(P::LBrace) || toks[end].is(P::LBracket))
          ++depth;
        else if (toks[end].is(P::RParen) || toks[end].is(P::RBrace) || toks[end].is(P::RBracket))
          --depth;
        else if (depth == 0 && toks[end].is(P::Comma))
          several = true;
        else if (depth == 0 && toks[end].is(P::Semi))
          break;
      }
      if (end >= toks.size())
        return;
      if (several)
      {
        // (C code naming one of them fails to link: kpp's names differ)
        counts.add("C variables of several declarators kept kpp's linkage");
        return;
      }
      // A variable its file keeps (cPrivate: one the definition of a private struct or union declares, e_exp.c's
      // `union { Uint64 u64; double d; } inf_union`, whose `private` cMakePrivate wrote) keeps kpp's linkage.
      if (cPrivate && cPrivate->count(cDeclName(v)))
      {
        counts.add("C variables of their file's types kept to their file");
        return;
      }
      cInsertBefore(toks[v->token].offset, "extern \"C\" ");
      if (!v->init && !v->bracedInit)
        insert(toks[end].offset, " = {}");
      counts.add("variables given C linkage (C)");
    }

