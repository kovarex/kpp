// Recursive-descent parser for the kpp subset, tolerant of C++ so that real C++ code bases can
// be used as benchmark input. Where C++ needs semantic knowledge to disambiguate (declaration vs.
// expression, template-id vs. less-than), this parser uses purely syntactic heuristics; the
// resolver later checks the guesses. Unknown macros are recognised by their ALL_CAPS spelling.
#include "parser.hpp"
#include "config.hpp"
#include "IntegerLiteral.hpp"
#include "tests.hpp"
#include "Restore.hpp"
#include "Ast/AstWalk.hpp"
#include <algorithm>
#include <atomic>
#include <cstring>
#include <optional>
#include <map>
#include <set>
#include <string>
#include <type_traits>
#include <unordered_set>

namespace
{
  struct Declarator
  {
    Type* type = nullptr;
    QualifiedName name;
    bool isFunction = false;
    Span<Decl*> params;
    uint32_t flags = 0;
    FunctionDecl::RefQualifier refQualifier = FunctionDecl::RefQualifier::None; // `f() &`, `f() &&`
    Expr* noexceptCondition = nullptr; // noexcept(expr)
    Expr* overrideCondition = nullptr; // override(expr), at overrideToken
    uint32_t overrideToken = UINT32_MAX;
    uint32_t asmLabel = UINT32_MAX;    // a C header's `__asm("_freopen")` after the parameters (FunctionDecl::asmLabel)
    Type* trailingReturn = nullptr;
    Expr* bitfield = nullptr;
    Expr* requiresClause = nullptr;
    Span<Expr*> structuredBindings;
    Span<Expr*> objectArgs; // FunctionDecl::objectArgs
    bool ofType = false; // the parameters of a function type, no function: `= 0` after them is an initializer
    bool ofParameter = false; // a function's or a template's: no other declarator declares a pack
    bool isPack = false; // `T (*...name)(int)`, `int (&...arrays)[N]`, `T (*...)(int)`
    bool nameInParentheses = false; // a parameter's `T(x)` (ParamDecl::nameInParentheses)
    // GCC's aligned and packed attributes written in the declarator, after its name or bounds: its own, not the other
    // declarators' (`int a __attribute__((aligned(16))), b;` aligns a): parseDeclarator.
    Expr* gnuAlignment = nullptr;
    bool gnuPacked = false;
    bool gnuWeak = false; // (its weak attribute too)
  };

  class Parser
  {
  public:
    Parser(std::vector<Token>& tokens, std::string_view text, SymbolTable& symbols, ParsedFile& out)
      : toks(tokens), text(text.data()), symbols(symbols), out(out), arena(out.arena)
    {
      kwImport = symbols.intern("import");
      kwDefine = symbols.intern("define");
      kwSuite = symbols.intern("SUITE");
      kwFlags = symbols.intern("flags");
      kwAssert = symbols.intern("assert");
      kwReleaseAssert = symbols.intern("release_assert");
      kwCaller = symbols.intern("caller");
      kwConditional = symbols.intern("conditional");
      kwUnderscore = symbols.intern("_");
      kwConfig = symbols.intern("config");
      kwNameof = symbols.intern("nameof");
      kwQualifiedNameof = symbols.intern("qualifiednameof");
      kwCheckValid = symbols.intern("checkValid");
      kwThisType = symbols.intern("This");
      kwCount = symbols.intern("count");
      kwValues = symbols.intern("values");
      kwStr = symbols.intern("str");
      kwEnumeratorName = symbols.intern("enumeratorName");
      kwIsValid = symbols.intern("isValid");
      kwTypes = symbols.intern("types");
      kwFromStr = symbols.intern("fromStr");
      kwUnderlyingType = symbols.intern("UnderlyingType");
      kwOptional = symbols.intern("Optional");
      kwUniquePtr = symbols.intern("UniquePtr");
      kwStd = symbols.intern("std");
      kwText = symbols.intern("text");
      kwTag = symbols.intern("Tag");
      kwTagField = symbols.intern("__tag");
      kwTagMethod = symbols.intern("tag");
      kwTypeMember = symbols.intern("type");
      kwMembers = symbols.intern("members");
      kwOwnMembers = symbols.intern("ownMembers");
      kwAlternatives = symbols.intern("alternatives");
      kwImplicit = symbols.intern("implicit");
      kwFallthrough = symbols.intern("fallthrough");
      kwBothConst = symbols.intern("both_const");
      kwClassConst = symbols.intern("class_const");
      kwSuper = symbols.intern("super");
      kwAccumulate = symbols.intern("accumulate");
      kwTest = symbols.intern("test");
      kwTestSuite = symbols.intern("suite");
      kwFile = symbols.intern("file");
      kwLibrary = symbols.intern("library");
      kwPackage = symbols.intern("package");
      kwDepends = symbols.intern("depends");
      kwTags = symbols.intern("tags");
      kwGenerate = symbols.intern("generate");
      kwFail = symbols.intern("fail");
      kwRequireThrows = symbols.intern("requireThrows");
      kwCheckThrows = symbols.intern("checkThrows");
      kwKppText = symbols.intern("__kpp_text");
      kwTextSlot = symbols.intern("__kpp_text_slot");
      kwCheck = symbols.intern("check");
      kwRequire = symbols.intern("require");
      kwMain = symbols.intern("main");
      kwCBool = symbols.intern("_Bool");
      kwGnuThread = symbols.intern("__thread");
    }

    void parseTranslationUnit()
    {
      size_t mark = scratch.size();
      if ((config || roles) && at(Kw::requires_))
      {
        // `requires config::platform == Platform::Windows;` first in a file: the file exists only
        // when the condition holds.
        advance();
        Expr* cond = parseExpression();
        expect(P::Semi, "expected ';' after the file's requires condition");
        std::optional<ConfigValue> value = configValue(cond);
        if (!roles && (!value || !value->isNumber)) // (format mode reads the whole file)
        {
          const char* undeclared = undeclaredConfig(cond);
          if (!inRecovery) // (what is wrong in the condition itself is said)
            out.diagnostics.push_back({cond->token, undeclared ? undeclared // (at the name, as a when's)
                                                               : "a file's requires needs a condition made of config constants, the enumerators they "
                                                                 "are compared with and integer literals (design.md 19)"});
        }
        else if (!roles)
        {
          out.declarationConditions.push_back({cond, nullptr, value->number != 0});
          if (value->number == 0)
          {
            out.decls = makeSpan<Decl*>(mark);
            return;
          }
        }
      }
      while (!at(TokenKind::End))
      {
        if (at(P::RBrace))
        {
          error("unexpected '}'");
          ++pos;
          continue;
        }
        parseDeclaration(Scope::Namespace);
      }
      everyAlternative.clear(); // (one outside any statement, a default argument's, is the checker's error, Walker's IndexExpr)
      for (uint32_t token : overrideConditions)
        out.diagnostics.push_back({token, "override(condition) goes on a member function, where its class declares it, and on no function template, "
                                          "static function, constructor or destructor"});
      // A --tests build's main is the test runner's (compiler/src/tests.cpp): the program's is renamed.
      if (testsEnabled() && out.path != testRunnerPath)
        for (size_t i = mark; i < scratch.size(); ++i)
          if (scratch[i]->kind == NodeKind::FunctionDecl)
          {
            auto* f = static_cast<FunctionDecl*>(scratch[i]);
            if (f->name.parts.size() == 1 && f->name.parts[0].symbol == kwMain && !f->name.global)
            {
              f->name.parts[0].symbol = symbols.intern("__kpp_program_main");
              for (uint32_t k = f->token; k < toks.size() && k < f->token + 64; ++k)
                if (toks[k].getKind() == TokenKind::Identifier && toks[k].id == kwMain)
                {
                  out.programMainOffset = toks[k].offset;
                  break;
                }
            }
          }
      // (and where a list of functions and classes names it, `private(main) i32 helper();`)
      if (testsEnabled() && out.path != testRunnerPath)
        for (ParsedFile::AudienceList& list : out.audienceLists)
          for (ParsedFile::AudienceList::Name& n : list.names)
            if (n.name.parts.size() == 1 && n.name.parts[0].symbol == kwMain)
              n.name.parts[0].symbol = symbols.intern("__kpp_program_main");
      out.decls = makeSpan<Decl*>(mark);
      privateTemplatesOwnTheirSpecializations();
    }
  private:
    enum class Scope { Namespace, Class, Enum, Local };

    // A specialization and a deduction guide declare no name: they are their template's, seen where it is (design.md 15),
    // so those of a template the file declares private (at its top level, or in a block of the same named namespace) are
    // private as their template is, unmarked: `private template <typename T> struct Traits;` and `template <> struct
    // Traits<f64> { ... }`. Until 2026-12-20 each was written private itself, and one left unmarked was the program's,
    // where its template was not found ("'Traits' is not declared (a specialization names its template)"). An explicit
    // instantiation of a class (`template struct Traits<i32>;`) is its template's too, also one written in a namespace around
    // the template's (`template struct geometry::Traits<i32>;`).
    void privateTemplatesOwnTheirSpecializations()
    {
      auto templateName = [](const Decl* d) -> uint32_t
      {
        if (d->kind == NodeKind::ExplicitInstantiationDecl)
          return instantiatedName(static_cast<const ExplicitInstantiationDecl*>(d))->last().symbol;
        const QualifiedName* name = d->kind == NodeKind::ClassDecl          ? &static_cast<const ClassDecl*>(d)->name
                                    : d->kind == NodeKind::FunctionDecl       ? &static_cast<const FunctionDecl*>(d)->name
                                    : d->kind == NodeKind::VariableDecl       ? &static_cast<const VariableDecl*>(d)->name
                                    : d->kind == NodeKind::DeductionGuideDecl ? &static_cast<const DeductionGuideDecl*>(d)->name
                                                                              : nullptr;
        return name && name->parts.size() == 1 && !name->last().special ? name->last().symbol : UINT32_MAX;
      };
      auto belongs = [](const Decl* d)
      {
        if (d->kind == NodeKind::DeductionGuideDecl)
          return true;
        if (d->kind == NodeKind::ExplicitInstantiationDecl)
          return static_cast<const ExplicitInstantiationDecl*>(d)->type && !static_cast<const ExplicitInstantiationDecl*>(d)->variable;
        if (d->flags & DF_Specialization)
          return true;
        return (d->kind == NodeKind::FunctionDecl && !static_cast<const FunctionDecl*>(d)->name.empty() &&
                static_cast<const FunctionDecl*>(d)->name.last().hasTemplateArgs) ||
               (d->kind == NodeKind::VariableDecl && !static_cast<const VariableDecl*>(d)->name.empty() &&
                static_cast<const VariableDecl*>(d)->name.last().hasTemplateArgs);
      };
      // (each declaration with the namespace it is in, by the names of its blocks from the top level)
      std::vector<std::pair<std::vector<uint32_t>, Decl*>> all;
      std::vector<uint32_t> path;
      auto walk = [&](auto& self, Span<Decl*> decls) -> void
      {
        for (Decl* d : decls)
          if (d->kind == NodeKind::NamespaceDecl && static_cast<NamespaceDecl*>(d)->name != UINT32_MAX)
          {
            auto* ns = static_cast<NamespaceDecl*>(d);
            size_t depth = path.size();
            if (ns->nested.parts.empty())
              path.push_back(ns->name);
            for (const NamePart& part : ns->nested.parts)
              path.push_back(part.symbol);
            self(self, ns->decls);
            path.resize(depth);
          }
          else
            all.push_back({path, d});
      };
      walk(walk, out.decls);
      // (a package's, a library's or a list's template too, design.md 15: its specializations in its file have its audience;
      // those of a package's or a library's in another file the resolver's index moves to it, specializationsToTheirAudience)
      struct TemplateAudience
      {
        bool filePrivate;
        uint8_t audience;
        uint16_t list;
      };
      auto same = [&](const TemplateAudience& a, const TemplateAudience& b)
      {
        return a.filePrivate == b.filePrivate && a.audience == b.audience &&
               (!a.list || out.audienceLists[a.list - 1].key == out.audienceLists[b.list - 1].key);
      };
      std::map<std::pair<std::vector<uint32_t>, uint32_t>, std::vector<TemplateAudience>> privateTemplates;
      for (const auto& [where, d] : all)
        if ((d->filePrivate || d->audience) && !d->templateParams.empty() && !belongs(d))
          if (uint32_t name = templateName(d); name != UINT32_MAX)
          {
            std::vector<TemplateAudience>& theirs = privateTemplates[{where, name}];
            TemplateAudience own{d->filePrivate, d->audience, d->audienceList};
            if (std::none_of(theirs.begin(), theirs.end(), [&](const TemplateAudience& t) { return same(t, own); }))
              theirs.push_back(own);
          }
      if (privateTemplates.empty())
        return;
      auto declaredIn = [&](const std::vector<uint32_t>& where, const Decl* d)
      {
        std::vector<uint32_t> in = where;
        if (d->kind == NodeKind::ExplicitInstantiationDecl)
        {
          const QualifiedName* name = instantiatedName(static_cast<const ExplicitInstantiationDecl*>(d));
          if (name->global)
            in.clear();
          for (size_t i = 0; i + 1 < name->parts.size(); ++i)
            in.push_back(name->parts[i].symbol);
        }
        return in;
      };
      for (const auto& [where, d] : all)
        if (!d->filePrivate && !d->audience && belongs(d))
          if (uint32_t name = templateName(d); name != UINT32_MAX)
            if (auto it = privateTemplates.find({declaredIn(where, d), name}); it != privateTemplates.end())
            {
              // (two of the name that see nothing of each other, `private(Belt) template <typename T> struct Traits` beside
              // `private(Crane) ...`: nothing here says whose it is)
              if (it->second.size() > 1)
                out.diagnostics.push_back({d->token, "a specialization, a deduction guide or an explicit instantiation of a template that this file "
                                                     "declares private to several audiences, which it could be of: rename one of the templates "
                                                     "(design.md 15)"});
              d->filePrivate = it->second[0].filePrivate;
              d->audience = it->second[0].audience;
              d->audienceList = it->second[0].list;
            }
    }
  public:
    bool isC() const { return dialect == Dialect::C; }
    bool isKpp() const { return dialect == Dialect::KppSource; }
    // `this` is the object here (--this-reference, design.md 23d), not in an enum's methods (the value already).
    bool thisIsObject() const { return out.thisReference && enumBodies == 0; }
    static bool isObjectThis(const Expr* e)
    {
      return e && e->kind == NodeKind::UnaryExpr && static_cast<const UnaryExpr*>(e)->operand &&
             static_cast<const UnaryExpr*>(e)->operand->kind == NodeKind::ThisExpr && static_cast<const ThisExpr*>(static_cast<const UnaryExpr*>(e)->operand)->form == 1;
    }
  private:
    // Backtracks to a saved position, undoing any token splits made after it.
    void restore(uint32_t save)
    {
      if (roles) // (format mode: what the abandoned reading made is no role)
        for (uint32_t i = save; i < pos && i < toks.size(); ++i)
          (*roles)[toks[i].offset] = 0;
      pos = save;
      while (!out.templateLists.empty() && out.templateLists.back().close >= save)
        out.templateLists.pop_back();
      while (!splits.empty() && splits.back().first >= save)
      {
        uint32_t at = splits.back().first;
        toks[at] = splits.back().second;
        toks.erase(toks.begin() + at + 1);
        splits.pop_back();
      }
    }

    // --- token access ---

    const Token& tok(int ahead = 0) const
    {
      size_t i = pos + size_t(ahead);
      return i < toks.size() ? toks[i] : toks.back();
    }
    bool at(TokenKind kind, int ahead = 0) const { return tok(ahead).getKind() == kind; }
    bool at(P p, int ahead = 0) const { return tok(ahead).is(p); }
    bool at(Kw k, int ahead = 0) const { return tok(ahead).is(k); }
    bool atIdent(int ahead = 0) const { return at(TokenKind::Identifier, ahead); }
    bool atIdent(uint32_t symbol, int ahead = 0) const { return atIdent(ahead) && tok(ahead).id == symbol; }
    // `C::*`, `game::Square::*` from token `ahead`: a pointer to member's class and star; the index
    // after the star, or 0.
    int memberPointerAhead(int ahead) const
    {
      int i = ahead;
      if (!atIdent(i))
        return 0;
      for (;;)
      {
        if (!atIdent(i))
          return 0;
        ++i;
        // `Holder<T>::*`: a class template's arguments on the way.
        if (at(P::Less, i))
        {
          int depth = 0;
          do
          {
            if (at(P::Less, i))
              ++depth;
            else if (at(P::Greater, i))
              --depth;
            else if (at(P::Shr, i))
              depth -= 2;
            else if (at(P::Semi, i) || at(P::LBrace, i) || at(P::RParen, i) || at(TokenKind::End, i))
              return 0;
            ++i;
          } while (depth > 0);
          if (depth < 0)
            return 0;
        }
        if (!at(P::ColonColon, i))
          return 0;
        if (at(P::Star, i + 1))
          return i + 2;
        ++i;
      }
    }
    std::string_view spelling(const Token& t) const { return std::string_view(text + t.offset, t.length); }
    std::string_view spelling(int ahead = 0) const { return spelling(tok(ahead)); }
    // What follows a string literal token's closing quote: a suffix the lexer kept in it (`"text"sv`: sv), one not
    // starting with '_' (a program's own, `"text"_x`, is a token of its own).
    std::string_view literalSuffix(const Token& t) const
    {
      std::string_view s = spelling(t);
      size_t quote = s.rfind('"');
      return quote == std::string_view::npos ? std::string_view() : s.substr(quote + 1);
    }
    // A message built here, kept as long as the file's nodes.
    const char* keptMessage(const std::string& message)
    {
      char* kept = static_cast<char*>(out.arena.allocate(message.size() + 1, 1));
      memcpy(kept, message.c_str(), message.size() + 1);
      return kept;
    }
    void advance()
    {
      if (pos < toks.size() - 1)
        ++pos;
    }
    bool accept(P p)
    {
      if (!at(p))
        return false;
      advance();
      return true;
    }
    bool accept(Kw k)
    {
      if (!at(k))
        return false;
      advance();
      return true;
    }
    bool expect(P p, const char* what)
    {
      if (accept(p))
        return true;
      error(what);
      return false;
    }
    // Closing '>' of a template argument list, splitting '>>', '>=' and '>>=' when needed.
    bool acceptTemplateClose()
    {
      if (accept(P::Greater))
        return true;
      Token t = toks[pos];
      if (t.is(P::Shr) || t.is(P::ShrAssign))
      {
        // Split into '>' and the rest, as C++ does for `>>` (never for `>=`: `x < 0 || x >= 5` is a
        // comparison). Inserting keeps earlier token indices valid, so speculative parses that
        // backtrack over this point re-parse the same token sequence.
        Token rest = t;
        rest.offset += 1;
        rest.length -= 1;
        std::string_view restSpelling = spelling(rest);
        rest.id = uint32_t(restSpelling == ">" ? P::Greater : P::GreaterEq);
        splits.push_back({pos, t});
        toks[pos].length = 1;
        toks[pos].id = uint32_t(P::Greater);
        toks.insert(toks.begin() + pos + 1, rest);
        advance();
        return true;
      }
      return false;
    }

    // The `>>` splits made at or after token `from` (acceptTemplateClose), and the same ones made again after a
    // restore to `from` undid them and another reading made splits of its own: a template argument read as a type
    // (`i32(const Pair<i32, Pair<f32, f32>>)`, split), then as a call that fails early (no split), then taken as the
    // type, from the position the type's reading ended at, which counts the split. So the template argument lists that the
    // type's reading had (ParsedFile::templateLists).
    std::vector<std::pair<uint32_t, Token>> splitsFrom(uint32_t from) const
    {
      std::vector<std::pair<uint32_t, Token>> taken;
      for (const auto& s : splits)
        if (s.first >= from)
          taken.push_back(s);
      return taken;
    }
    std::vector<ParsedFile::TemplateList> listsFrom(uint32_t from) const
    {
      auto first = std::find_if(out.templateLists.begin(), out.templateLists.end(), [&](const ParsedFile::TemplateList& l) { return l.open >= from; });
      return {first, out.templateLists.end()};
    }
    void redoSplits(uint32_t from, const std::vector<std::pair<uint32_t, Token>>& taken, const std::vector<ParsedFile::TemplateList>& lists)
    {
      restore(from);
      for (const auto& [index, original] : taken)
      {
        Token rest = original;
        rest.offset += 1;
        rest.length -= 1;
        rest.id = uint32_t(spelling(rest) == ">" ? P::Greater : P::GreaterEq);
        splits.push_back({index, original});
        toks[index].length = 1;
        toks[index].id = uint32_t(P::Greater);
        toks.insert(toks.begin() + index + 1, rest);
      }
      out.templateLists.insert(out.templateLists.end(), lists.begin(), lists.end());
    }

    bool isAllCaps(std::string_view s) const
    {
      if (s.size() < 2)
        return false;
      bool letter = false;
      for (char c : s)
      {
        if (c >= 'a' && c <= 'z')
          return false;
        if (c >= 'A' && c <= 'Z')
          letter = true;
      }
      return letter;
    }
    // (a name in capitals, or a macro of specifier words of the C++ the converter reads: Cycles' ccl_device,
    // ParsedFile::specifierMacros)
    bool atMacroName(int ahead = 0) const
    {
      return atIdent(ahead) &&
             (isAllCaps(spelling(ahead)) || out.isMacroOf(out.specifierMacros, spelling(ahead), tok(ahead).offset));
    }
    // A macro the parse of the C++ the converter reads passes over where a specifier or a qualifier stands: one of
    // specifier words (ParsedFile::specifierMacros), or a function-like one of nothing with its arguments
    // (ParsedFile::nothingFunctionMacros: Vulkan Memory Allocator's `const VkMemoryRequirements* VMA_NOT_NULL
    // VMA_LEN_IF_NOT_NULL(allocationCount) pVkMemoryRequirements`).
    bool atSpecifierMacro(int ahead = 0) const
    {
      if (!atIdent(ahead))
        return false;
      std::string_view s = spelling(ahead);
      const size_t offset = tok(ahead).offset;
      return out.isMacroOf(out.specifierMacros, s, offset) || (out.isMacroOf(out.nothingFunctionMacros, s, offset) && at(P::LParen, ahead + 1));
    }
    void skipSpecifierMacro()
    {
      bool arguments = out.isMacroOf(out.nothingFunctionMacros, spelling(), tok().offset) && at(P::LParen, 1);
      advance();
      if (arguments)
        skipBalanced();
    }
    // A name beside a string literal in the C or C++ the converter reads is a macro whatever its case: nothing else
    // stands there (`"read %" SDL_PRIu32 " bytes"`, SDL_stdinc.h's format of a Uint32), and its text is the
    // converter's to write (a string macro's literals).
    bool atPastedName(int ahead = 0) const { return dialect == Dialect::Cpp ? atIdent(ahead) : atMacroName(ahead); }
    // After such a name, a function-like macro's arguments, which its use takes there in the C or C++ the converter
    // reads: its expansion is literals too, `"drivers (" OPENSSL_MSTR(DEVCRYPTO_REQUIRE_ACCELERATED) "=use only
    // accelerated drivers, "` (OpenSSL's e_devcrypto.c, whose OPENSSL_MSTR stringizes its argument's expansion), which
    // the converter writes as they are. Until 2026-12-08 the literal ended before the name: "expected '}' to close
    // initializer". (Not in kpp, whose literals concatenate with literals alone.)
    void skipPastedMacroArguments()
    {
      if (!isKpp() && toks[pos - 1].getKind() == TokenKind::Identifier && at(P::LParen))
        skipBalanced();
    }

    // A name in capitals used where a declaration stands as C++ uses a macro (`GENERATED_BODY()`, `DECLARE_FIELD;`, a
    // call among an enum's values): C++'s, which the parser cannot expand and passes over (the converter's input). kpp
    // has no macros (design.md 7), so in kpp source it is an error: the resolver never sees it, and a struct of Unreal's
    // with its UE_PRIVATE_DECLARE_ERROR_FIELD left unexpanded declared none of its fields, without a word.
    void macroUseInKpp(uint32_t at, const char* what)
    {
      if (isKpp())
        out.diagnostics.push_back({at, what});
    }

    static bool isDeclStartKeyword(Kw k)
    {
      switch (k)
      {
        case Kw::const_: case Kw::volatile_: case Kw::static_: case Kw::virtual_: case Kw::inline_:
        case Kw::constexpr_: case Kw::consteval_: case Kw::constinit_: case Kw::explicit_: case Kw::friend_:
        case Kw::extern_: case Kw::mutable_: case Kw::typedef_: case Kw::class_: case Kw::struct_:
        case Kw::union_: case Kw::enum_: case Kw::auto_: case Kw::typename_: case Kw::template_:
        case Kw::using_: case Kw::operator_: case Kw::namespace_: case Kw::thread_local_: case Kw::decltype_:
        case Kw::void_: case Kw::bool_: case Kw::char_: case Kw::char8_t_: case Kw::char16_t_: case Kw::char32_t_:
        case Kw::wchar_t_: case Kw::short_: case Kw::int_: case Kw::long_: case Kw::signed_: case Kw::unsigned_:
        case Kw::float_: case Kw::double_: case Kw::when_:
          return true;
        default:
          return false;
      }
    }

    // --- diagnostics and recovery ---

    // A string the parser reads itself (a language name, an import path, a test's name): a line
    // splice in it is an error (an expression's literal is read through tokenSpelling).
    void noSplice()
    {
      if (tok().spliced)
        error("a line splice in this string is not supported");
    }

    // In the body of a struct written in kpp (design.md "struct and class": a public value type);
    // C's structs (imported headers) are C's.
    bool inStruct() const
    {
      return !isC() && currentParent && currentParent->kind == NodeKind::ClassDecl && static_cast<const ClassDecl*>(currentParent)->keyword == Kw::struct_ &&
             !static_cast<const ClassDecl*>(currentParent)->isTypedUnion;
    }

    // At co_return, co_await, co_yield: kpp has no coroutines, and a statement that only reads like one
    // would be a silent wrong answer. (The C++ the converter reads keeps its reading.)
    void refuseCoroutine()
    {
      if (isKpp() && !at(Kw::return_))
        error("coroutines are not supported");
    }

    // An error at a token read before (a template header's requires clause, on a declaration that takes none).
    void errorAt(uint32_t token, const char* message)
    {
      allErrors.push_back({token, message});
      out.diagnostics.push_back({token, message});
    }

    void error(const char* message)
    {
      allErrors.push_back({pos, message});
      if (inRecovery)
        return;
      inRecovery = true;
      // (the lexer's error token for a line splice inside a token: that is the cause, whatever was expected)
      if (at(TokenKind::Error) && spelling().starts_with("\\"))
        message = "a line splice inside a token (C++ joins the two lines into one token; kpp does not read it so yet)";
      out.diagnostics.push_back({pos, message});
    }

    // Skips a balanced bracket group starting at the current opening token.
    void skipBalanced()
    {
      P open = P(tok().id);
      P close = open == P::LParen ? P::RParen : open == P::LBracket ? P::RBracket : open == P::LBrace ? P::RBrace : P::Greater;
      int level = 0;
      for (;;)
      {
        if (at(TokenKind::End))
          return;
        if (at(open))
          ++level;
        else if (at(close))
        {
          --level;
          if (level == 0)
          {
            advance();
            return;
          }
        }
        advance();
      }
    }

    // Skips to the end of the current declaration or statement: past the next ';' at nesting
    // level 0, past a balanced '{...}', or up to (not past) a closing '}'.
    void recover()
    {
      int level = 0;
      for (;;)
      {
        if (at(TokenKind::End))
          break;
        if (at(P::LParen) || at(P::LBracket))
          ++level;
        else if (at(P::RParen) || at(P::RBracket))
        {
          if (level > 0)
            --level;
        }
        else if (level == 0 && at(P::Semi))
        {
          advance();
          break;
        }
        else if (level == 0 && at(P::LBrace))
        {
          skipBalanced();
          accept(P::Semi);
          break;
        }
        else if (level == 0 && at(P::RBrace))
          break;
        advance();
      }
      inRecovery = false;
    }

    // `This::kind` in a class's own base clause: named through the type `This` (QualifiedName::typeQualifier, as
    // `decltype(e)::kind` is), which the indexer marks with the class (markThisInBaseClause). As a name's first part
    // it would be looked up around the class, where `This` is an outer class or nothing.
    void qualifyThroughThis(Type* type, uint32_t from)
    {
      bool written = false;
      for (uint32_t i = from; i + 1 < pos && !written; ++i)
        written = toks[i].getKind() == TokenKind::Identifier && toks[i].id == kwThisType && toks[i + 1].is(P::ColonColon);
      if (!written || isC())
        return;
      auto qualify = [&](QualifiedName& name, uint32_t token)
      {
        if (name.parts.size() < 2 || name.global || name.typeQualifier || name.parts[0].symbol != kwThisType || name.parts[0].hasTemplateArgs || name.parts[0].special)
          return;
        NamedType* self = node<NamedType>(token);
        self->name.parts = Span<NamePart>{name.parts.data, 1};
        name.typeQualifier = self;
        name.parts = Span<NamePart>{name.parts.data + 1, name.parts.count - 1};
      };
      forEachNode(type, [&](Node* n)
      {
        if (n->kind == NodeKind::NamedType)
          qualify(static_cast<NamedType*>(n)->name, n->token);
        else if (n->kind == NodeKind::NameExpr)
          qualify(static_cast<NameExpr*>(n)->name, n->token);
      });
    }

    // --- arena helpers ---

    template<typename T>
    T* node(uint32_t token)
    {
      T* n = arena.make<T>();
      n->kind = nodeKindOf<T>();
      n->token = token;
      if (roles)
        noteRole(token, uint8_t(uint8_t(nodeKindOf<T>()) + 1), true);
      if constexpr (std::is_same_v<T, LiteralExpr> || std::is_same_v<T, DecltypeType>)
        n->file = &out;
      ++out.nodeCount;
      return n;
    }
    // The text of `__func__` in the body of f, the function whose body the parse is in (currentParent), as a symbol: its
    // own name, unqualified, as clang and g++ give it ([dcl.fct.def.general] 8 leaves it to the implementation). In a
    // lambda's body (lambdaBodyOf is f) the closure's function call operator's, `operator()`; an operator function's
    // `operator` and its operator (`operator<=`, `operator()`, `operator[]`; an allocation function's and a literal
    // operator's are their names), a destructor's `~` and its class's name, and a conversion function's `operator` and its
    // type as the declaration writes it (`operator i32`, `operator Box<T*>`: g++'s; clang's spells the type as it
    // prints types). Until 2026-12-15 a lambda's was the enclosing function's name (`outer` where C++ gives `operator()`),
    // and in an operator function, a destructor or a conversion function `__func__` was not declared.
    uint32_t functionNameText(const FunctionDecl* f)
    {
      return lambdaBodyOf == f ? symbols.intern("operator()") : namePartText(f->name.last());
    }

    // The text of one part of a name, as functionNameText writes a function's own.
    uint32_t namePartText(const NamePart& own)
    {
      if (own.special == 0)
        return own.symbol;
      if (own.special == 1)
        return own.symbol == UINT32_MAX ? UINT32_MAX : symbols.intern("~" + std::string(symbols.name(own.symbol)));
      if (own.special == 2)
      {
        if (own.opToken == uint32_t(P::LParen) || own.opToken == uint32_t(P::LBracket))
          return symbols.intern(own.opToken == uint32_t(P::LParen) ? "operator()" : "operator[]");
        return own.opToken ? symbols.intern("operator" + std::string(punctuatorSpelling(P(own.opToken)))) : UINT32_MAX;
      }
      if (own.special != 3 || !own.convType)
        return UINT32_MAX;
      // (the type's tokens, from the one after `operator` to the `(` of the parameters, at no depth of brackets:
      // `decltype(x)`'s and a template argument's parentheses are inside one; words apart by a space, as `const char*`
      // writes them. A type's node has the token that makes it, a pointer's its `*`: the type starts before it.)
      uint32_t first = own.convType->token;
      while (first > 0 && !toks[first - 1].is(Kw::operator_))
        --first;
      if (first == 0)
        return UINT32_MAX;
      std::string name = "operator ";
      int depth = 0;
      for (uint32_t t = first; t < toks.size() && toks[t].getKind() != TokenKind::End; ++t)
      {
        const Token& k = toks[t];
        if (depth == 0 && k.is(P::LParen) && !(t > 0 && toks[t - 1].is(Kw::decltype_)))
          break;
        if (k.is(P::LParen) || k.is(P::LBracket) || k.is(P::Less))
          ++depth;
        else if (k.is(P::RParen) || k.is(P::RBracket) || k.is(P::Greater))
          --depth;
        else if (k.is(P::Shr))
          depth -= 2;
        bool wordLike = k.getKind() == TokenKind::Identifier || k.getKind() == TokenKind::Keyword || k.getKind() == TokenKind::Number;
        if (wordLike && name.size() > 9 && (isalnum((unsigned char)name.back()) || name.back() == '_'))
          name += ' ';
        name += spelling(k);
        if (depth < 0)
          return UINT32_MAX;
      }
      return symbols.intern(name);
    }
    // `__func__`, MSVC's `__FUNCTION__` and GCC's `__PRETTY_FUNCTION__` in a function's body, `ahead` tokens on.
    bool atFunctionText(int ahead = 0) const
    {
      return atIdent(ahead) && currentParent && currentParent->kind == NodeKind::FunctionDecl &&
             (spelling(tok(ahead)) == "__func__" || spelling(tok(ahead)) == "__FUNCTION__" || spelling(tok(ahead)) == "__PRETTY_FUNCTION__");
    }

    // The text of `nameof(e)`: the last name of `x`, `Direction::Up`, `this.sprite` or `this`, in parentheses or not. None
    // (UINT32_MAX, an error) for what has no name, `f(x)`, `cells[1]`, `-x`, `5`: until 2026-12-29 a token of it, silently,
    // `(`, `[`, `-` and `5`. None yet for `p.[m]`: its member's, which the walk of each element writes.
    uint32_t nameofText(const Expr* e)
    {
      while (e && e->kind == NodeKind::ParenExpr)
        e = static_cast<const ParenExpr*>(e)->inner;
      const QualifiedName* name = !e                                ? nullptr
                                  : e->kind == NodeKind::NameExpr   ? &static_cast<const NameExpr*>(e)->name
                                  : e->kind == NodeKind::MemberExpr ? &static_cast<const MemberExpr*>(e)->member
                                                                    : nullptr;
      if (name && e->kind == NodeKind::MemberExpr && static_cast<const MemberExpr*>(e)->dynamicMember)
        return UINT32_MAX;
      const bool self = e && (e->kind == NodeKind::ThisExpr || (e->kind == NodeKind::UnaryExpr && static_cast<const UnaryExpr*>(e)->implicitThis));
      const uint32_t text = self ? symbols.intern("this") : name && !name->empty() ? namePartText(name->last()) : UINT32_MAX;
      if (text == UINT32_MAX && e)
        errorAt(e->token, "nameof takes a name, `x`, `Direction::Up` or `this.sprite`: this expression has none");
      return text;
    }

    // In a function body: a function among the declarations around (a lambda's body and a local class's members are in one).
    bool insideFunction() const
    {
      for (const Decl* p = currentParent; p; p = p->parent)
        if (p->kind == NodeKind::FunctionDecl)
          return true;
      return false;
    }
    // A class or enumeration that TypeTable's names tell apart by a number, not by its name alone (ClassDecl::number).
    void numberType(Decl* d, bool anonymous)
    {
      if (anonymous || (d->flags & DF_Specialization) || insideFunction())
        setNumber(d, numberingFunction && insideFunction() ? (unitTypes++ | NumberInFunction) : numberedTypes++);
    }
    // A function at file or class level whose body is parsed now: its lambdas and the classes and enumerations numbered in its
    // body count in it, named by its tag, a hash of its file's tag, its header's tokens and the names of the classes and
    // namespaces it is in (the first free one: two functions
    // of one header, or a hash that is another's), so that a lambda or a class added to one function renumbers no other's: a
    // compile server keeps their code (until 2026-11-10 they counted in their file, and one added above them generated the
    // program in full: "a lambda or a local type was renumbered", 6.3 s for a lambda added to ElectricNetworkValues.kpp).
    void beginNumbering(FunctionDecl* f, uint32_t bodyStart)
    {
      uint32_t file = out.lambdaTag ? out.lambdaTag : out.index;
      uint32_t h = 2166136261u;
      auto mix = [&](std::string_view s)
      {
        for (unsigned char c : s)
          h = (h ^ c) * 16777619u;
        h = (h ^ 0xffu) * 16777619u; // (between tokens)
      };
      char fileText[16];
      snprintf(fileText, sizeof fileText, "%08x", file);
      mix(fileText);
      for (uint32_t t = f->token; t < bodyStart && t < toks.size(); ++t)
        mix(spelling(toks[t]));
      // (and the names of the classes and namespaces around it, which a header in a class does not write: every fixture test's
      // body is `void __kpp_body()` in a class of its own (parseTest), which took the first free tag in the file's order, so that
      // a fixture test added above another renumbered the other's lambdas, its code generated in full; until 2026-11-27)
      for (Decl* p = f->parent; p; p = p->parent)
        if (p->kind == NodeKind::ClassDecl && !static_cast<ClassDecl*>(p)->name.empty())
          mix(symbols.name(static_cast<ClassDecl*>(p)->name.last().symbol));
        else if (p->kind == NodeKind::EnumDecl && !static_cast<EnumDecl*>(p)->name.empty())
          mix(symbols.name(static_cast<EnumDecl*>(p)->name.last().symbol));
        else if (p->kind == NodeKind::NamespaceDecl && static_cast<NamespaceDecl*>(p)->name != UINT32_MAX)
          mix(symbols.name(static_cast<NamespaceDecl*>(p)->name));
      while (h == 0 || h == file || !numberingTags.insert(h).second)
        h = (h ^ 0x9e3779b9u) * 16777619u;
      f->numberingTag = h;
      numberingFunction = f;
      unitLambdas = 0;
      unitTypes = 0;
      unitAutoBase = autoCount;
      unitAutos = 0;
    }
    // A local's number in the function at file or class level (VariableDecl::number): a static one's among the static ones, any
    // other's among those of its name, so that another local written before a constant leaves the constant's name in the program.
    void numberLocal(VariableDecl* v, Scope scope)
    {
      if (scope != Scope::Local)
        return;
      if (v->flags & (DF_Static | DF_ThreadLocal))
      {
        v->number = numberedLocals++;
        return;
      }
      const uint32_t name = v->name.empty() ? UINT32_MAX : v->name.last().symbol;
      v->number = uint32_t(std::count(numberedNames.begin(), numberedNames.end(), name));
      numberedNames.push_back(name);
    }
    template<typename T>
    T* decl(uint32_t token)
    {
      T* d = node<T>(token);
      d->parent = currentParent;
      d->access = currentAccess;
      if (currentAccess == Access::Private)
      {
        d->labelAudience = currentAudience.audience;
        d->audienceList = currentAudience.list;
      }
      d->file = &out;
      if (externC)
        d->flags |= DF_ExternC;
      if constexpr (std::is_same_v<T, ClassDecl> || std::is_same_v<T, EnumDecl>)
      {
        if (currentParent && currentParent->kind == NodeKind::FunctionDecl)
          static_cast<FunctionDecl*>(currentParent)->declaresTypes = true;
        ++typesMade;
      }
      ++out.declCount;
      return d;
    }
    // A generic lambda and a `for constexpr` are patterns: code is what each instance or each element has a copy of, and its
    // classes and enumerations, as they are written, depend on what the pattern leaves unbound (ClassDecl::patterns).
    static void notePattern(Node* code)
    {
      forEachNode(code, [](Node* n)
      {
        if (n->kind == NodeKind::ClassDecl && !static_cast<ClassDecl*>(n)->isClosure)
          ++static_cast<ClassDecl*>(n)->patterns;
        else if (n->kind == NodeKind::EnumDecl)
          ++static_cast<EnumDecl*>(n)->patterns;
      });
    }
    template<typename T>
    static constexpr NodeKind nodeKindOf();

    template<typename T>
    Span<T> makeSpan(size_t mark)
    {
      Span<T> span;
      span.count = uint32_t(scratch.size() - mark);
      span.data = arena.array(reinterpret_cast<T*>(scratch.data() + mark), span.count);
      scratch.resize(mark);
      return span;
    }
    template<typename T>
    Span<T> makeSpanOf(const std::vector<T>& items)
    {
      Span<T> span;
      span.count = uint32_t(items.size());
      span.data = arena.array(items.data(), items.size());
      return span;
    }

    struct DepthGuard
    {
      DepthGuard(Parser& p) : p(p) { ++p.depth; }
      ~DepthGuard() { --p.depth; }

      Parser& p;
    };

    // --- attributes and other things we skip ---

    // The tokens from pos that attributes take (`[[...]]`, `__attribute__((...))`, `__declspec(...)`), read without
    // their effects; 0 when none, or when one is not closed.
    int attributesAhead() const
    {
      int i = 0;
      for (;;)
      {
        int open = at(P::LBracket, i) && at(P::LBracket, i + 1)                                                  ? i
                   : atIdent(i) && (spelling(i) == "__attribute__" || spelling(i) == "__declspec") && at(P::LParen, i + 1) ? i + 1
                                                                                                                          : -1;
        if (open < 0)
          return i;
        int depth = 0;
        for (i = open; !at(TokenKind::End, i); ++i)
          if (at(P::LBracket, i) || at(P::LParen, i))
            ++depth;
          else if ((at(P::RBracket, i) || at(P::RParen, i)) && --depth == 0)
            break;
        if (at(TokenKind::End, i))
          return 0;
        ++i;
      }
    }

    // One attribute of a `[[...]]` list by its name, at the current token: kpp's own and C++'s, and MSVC's (vendor "msvc")
    // that say the same.
    void readAttribute(std::string_view vendor)
    {
      std::string_view a = atIdent() ? symbols.name(tok().id) : spelling(); // (by its name: a token the parser wrote has its test's place, parseTest)
      if (a.size() > 4 && a.starts_with("__") && a.ends_with("__"))
        a = a.substr(2, a.size() - 4); // (C23's other spelling of its own, a C header's: `[[__noreturn__]]`)
      if (vendor == "clang" ? a != "noinline" : vendor == "msvc" ? a != "no_unique_address" && a != "noinline" && a != "forceinline" : !vendor.empty())
        return;
      if (a == "noinline")
        pendingAttributes |= ATTR_NoInline;
      else if (a == "forceinline")
        pendingAttributes |= ATTR_ForceInline;
      else if (a == "vectorcall")
        pendingAttributes |= ATTR_VectorCall;
      else if (a == "packed" && isKpp() && at(P::LParen, 1))
      {
        // `[[packed(N)]]`: the class laid out as under `#pragma pack(N)` (ClassDecl::pack), each member's
        // alignment at most N; the converter writes it for C++'s pragma.
        std::string_view n = at(TokenKind::Number, 2) && at(P::RParen, 3) ? spelling(2) : std::string_view();
        if (n != "1" && n != "2" && n != "4" && n != "8" && n != "16")
          errorAt(pos, "[[packed(N)]] takes 1, 2, 4, 8 or 16, as #pragma pack does");
        else
        {
          pendingPack = uint8_t(atoi(std::string(n).c_str()));
          pendingPackAt = pos;
        }
      }
      else if (a == "packed")
        pendingAttributes |= ATTR_Packed;
      else if (a == "c" && isKpp())
        pendingAttributes |= ATTR_C;
      else if (a == "foreign_vtable")
        pendingAttributes |= ATTR_ForeignVtable;
      else if (a == "nodiscard")
        pendingAttributes |= ATTR_NoDiscard;
      else if (a == "noreturn" || a == "_Noreturn")
        pendingAttributes |= ATTR_NoReturn;
      else if (a == "no_unique_address")
        pendingAttributes |= ATTR_NoUniqueAddress; // (`msvc::` is the spelling MSVC honours: Unreal's UE_NO_UNIQUE_ADDRESS
                                                   // converted for Windows; skipped until 2026-11-30, its member took storage)
      else if (a == "maybe_unused")
        pendingAttributes |= ATTR_MaybeUnused;
      else if (a == "__kpp_startup")
        pendingAttributes |= ATTR_Startup;
      else if (a == "deprecated")
      {
        pendingAttributes |= ATTR_Deprecated;
        pendingDeprecation = at(P::LParen, 1) && at(TokenKind::String, 2) ? pos + 2 : UINT32_MAX; // its reason
      }
    }

    // `[[a, b(...), gnu::c(...)]]`, each attribute by its name. GNU's (`gnu::`, or every one of `[[using gnu: b, c]]`) are
    // __attribute__'s, as GCC and clang have them (readGnuAttribute); one kpp does not know says nothing, as C++ has it
    // ([dcl.attr.grammar] 6). (Until 2026-12-22 the first alone was read, and of GNU's noreturn alone:
    // `[[gnu::packed]]` and `[[gnu::aligned(16)]]` laid nothing out, silently, and so did `[[maybe_unused, noinline]]`.)
    void parseBracketAttributes()
    {
      const uint32_t open = pos;
      advance();
      advance();
      std::string_view vendorOfAll;
      if (at(Kw::using_) && atIdent(1) && at(P::Colon, 2))
      {
        vendorOfAll = spelling(1);
        for (int i = 0; i < 3; ++i)
          advance();
      }
      while (!at(TokenKind::End) && !at(P::RBracket))
      {
        if (at(P::LParen) || at(P::LBracket) || at(P::LBrace))
        {
          skipBalanced(); // (its arguments)
          continue;
        }
        if (!atIdent() && !at(TokenKind::Keyword))
        {
          advance(); // (a comma)
          continue;
        }
        std::string_view vendor = vendorOfAll;
        if (at(P::ColonColon, 1) && (atIdent(2) || at(TokenKind::Keyword, 2)))
        {
          vendor = spelling();
          advance();
          advance();
        }
        if (vendor == "gnu" || vendor == "__gnu__")
          readGnuAttribute();
        else
        {
          readAttribute(vendor);
          advance();
        }
      }
      if (at(P::RBracket) && at(P::RBracket, 1))
      {
        advance();
        advance();
        return;
      }
      int level = 2;
      while (level > 0 && !at(TokenKind::End))
      {
        if (at(P::LBracket))
          ++level;
        else if (at(P::RBracket))
          --level;
        advance();
      }
      // `i32 cells[[] { return 4; }()];`: `[[` begins an attribute in C++ too ([dcl.attr.grammar] 7), where this is an error.
      // Until 2026-12-22 the bound was skipped as one, and cells was a single i32, silently.
      if (level == 0)
        errorAt(open, "`[[` begins an attribute, which ends with `]]`: write a bound that begins with a lambda in parentheses, "
                      "`[([] {...}())]`");
    }

    void skipAttributes()
    {
      for (;;)
      {
        if (at(P::LBracket) && at(P::LBracket, 1))
          parseBracketAttributes();
        else if (at(Kw::alignas_) && at(P::LParen, 1))
        {
          // `alignas(16)`: kept for the class declared next (ignored elsewhere for now). A type that
          // starts with a keyword (`alignas(double)`, `alignas(unsigned char)`) is C++'s
          // alignas(alignof(type)) ([dcl.align] 3): an alignof node. A name stays an expression
          // (`alignas(N)` and `alignas(T)` read alike), whose type codegen tells (alignmentValue).
          uint32_t start = pos;
          advance();
          advance();
          bool typeFirst = false;
          if (at(TokenKind::Keyword))
            switch (Kw(tok().id))
            {
              case Kw::bool_: case Kw::char_: case Kw::char8_t_: case Kw::char16_t_: case Kw::char32_t_: case Kw::wchar_t_:
              case Kw::short_: case Kw::int_: case Kw::long_: case Kw::signed_: case Kw::unsigned_: case Kw::float_:
              case Kw::double_: case Kw::void_: case Kw::const_: case Kw::volatile_: case Kw::struct_: case Kw::class_:
              case Kw::enum_: case Kw::union_: case Kw::decltype_: case Kw::typename_:
                typeFirst = true;
                break;
              default:
                break;
            }
          // kpp's number names and the built-in ones (`alignas(u32)`, `alignas(size_t)`), which nothing declares:
          // types too (an expression of the name had no value).
          if (!typeFirst && at(P::RParen, 1) && (atBuiltinTypeIdent() || (atIdent() && isKppNumberName(spelling()))))
            typeFirst = true;
          Type* alignedAs = typeFirst ? parseType() : nullptr;
          if (alignedAs && at(P::LBracket))
            alignedAs = parseArraySuffixes(alignedAs);
          if (alignedAs)
          {
            SizeofExpr* s = node<SizeofExpr>(start);
            s->sizeofKind = Kw::alignof_;
            s->type = alignedAs;
            pendingAlignment = s;
          }
          else
            pendingAlignment = parseExpression();
          expect(P::RParen, "expected ')' after alignas");
        }
        else if (atIdent() && spelling() == "__declspec" && at(P::LParen, 1) && atIdent(2) && spelling(2) == "align" && at(P::LParen, 3))
        {
          // `__declspec(align(16))`, winnt.h's DECLSPEC_ALIGN (CONTEXT, M128A, XSAVE_FORMAT): the
          // alignment of the class or variable declared next, as alignas. RtlCaptureContext stores
          // into a CONTEXT with aligned SSE moves; one aligned to 8 crashed StackWalker.
          advance();
          advance();
          advance();
          advance();
          pendingAlignment = parseExpression();
          expect(P::RParen, "expected ')' after __declspec(align(...)");
          expect(P::RParen, "expected ')' after __declspec(align(...)");
        }
        else if (isC() && atIdent() && spelling() == "__kpp_pack" && at(P::LParen, 1))
        {
          // The #pragma pack in force at a struct's definition (applyPragmaPack, the C import).
          pendingPack = uint8_t(atoi(std::string(spelling(2)).c_str()));
          for (int i = 0; i < 4; ++i)
            advance();
        }
        else if (isC() && atIdent() && spelling() == "__pragma" && at(P::LParen, 1) && atIdent(2) && spelling(2) == "pack")
        {
          error("__pragma(pack(...)) reached the C parser: the preprocessor keeps it as #pragma pack");
          advance();
          skipBalanced();
        }
        else if (atIdent() && spelling() == "__attribute__" && at(P::LParen, 1) && at(P::LParen, 2))
          parseGnuAttributes();
        else if (atIdent() && (spelling() == "__declspec" || spelling() == "__attribute__" || spelling() == "__pragma" ||
                               spelling() == "alignas") && at(P::LParen, 1))
        {
          bool declspec = spelling() == "__declspec";
          advance();
          uint32_t from = pos;
          skipBalanced();
          // MSVC's noreturn, a C header's way to say what [[noreturn]] says: the UCRT's `__declspec(noreturn) void
          // exit(int)`, windows.h's ExitProcess (DECLSPEC_NORETURN); GCC's in parseGnuAttributes
          if (declspec)
            for (uint32_t i = from; i < pos && i < toks.size(); ++i)
              if (toks[i].getKind() == TokenKind::Identifier && (spelling(toks[i]) == "noreturn" || spelling(toks[i]) == "__noreturn__"))
                pendingAttributes |= ATTR_NoReturn;
        }
        else if (atIdent() && (spelling() == "__forceinline" || spelling() == "__inline" || spelling() == "__inline__" || spelling() == "__cdecl" ||
                               spelling() == "__stdcall" || spelling() == "__fastcall" || spelling() == "__vectorcall" ||
                               spelling() == "__restrict" || spelling() == "__unaligned" || spelling() == "__thiscall" ||
                               spelling() == "__ptr64" || spelling() == "__ptr32" || spelling() == "__sptr" ||
                               spelling() == "__uptr" || spelling() == "__clrcall" || spelling() == "__w64"))
          advance();
        else if (isC() && atIdent() && spelling() == "_Noreturn")
        {
          pendingAttributes |= ATTR_NoReturn; // C11's function specifier: FreeBSD's and musl's stdlib.h, `_Noreturn void abort(void);`
          advance();
        }
        else if (at(TokenKind::Directive))
          advance();
        else
          return;
      }
    }

    // GCC's `__attribute__((a, b(...), ...))`, each attribute by its name with or without its underscores (`__packed__`).
    // aligned(N) is an alignment, as alignas (MinGW-w64's align(N) too, its spelling of `__declspec(align(N))`), and
    // aligned without N GCC's largest (biggestAlignment): pendingAlignment and pendingGnuAlignment. packed sets
    // pendingGnuPacked, mode (a type of another size) pendingGnuMode; what they are written on decides what they align,
    // pack or resize (pendingGnuPacked's comment, pushDecl). noreturn is [[noreturn]] (glibc's `exit (int) __attribute__
    // ((__noreturn__))`), noinline [[noinline]] (libbacktrace's backtrace_full, which skips its own frame; until
    // 2026-12-02 skipped, so that a release build could inline it), and vector_size makes pushDecl leave a C typedef
    // out (kpp's is an error). target("...") is the instruction sets a function's code may use, in pendingGnuTarget
    // (FunctionDecl::target; until 2026-12-01 skipped, so that LLVM selected none of SDL3's SSSE3 and AVX2
    // instructions). returns_twice is a function's whose call returns twice, in pendingGnuReturnsTwice (MinGW-w64's
    // __intrinsic_setjmpex, FunctionDecl::returnsTwice; until 2026-12-05 skipped, a call of it a plain one). constructor
    // makes a function run at startup (FunctionDecl::constructorAttribute), weak makes a function or a global variable one
    // that the link may miss, or replace (FunctionDecl::weak, VariableDecl::weak; until 2026-12-23 skipped, so that a missing
    // one was an undefined symbol), and those that would run other code, or give a
    // name other code, are errors in kpp (until 2026-12-22 all were skipped, silently). The others say nothing a
    // declaration's type, layout or behaviour keeps (format, unused, visibility, ...). (Until 2026-11-30 only an aligned(N) first
    // in its list was read: packed was skipped, so glibc's epoll_event, ALSA's, xcb's and PulseAudio's packed structs,
    // curl's smb.h ones and the game's zstd's unalign16 had C's padding, and mode was skipped.)
    void parseGnuAttributes()
    {
      advance();
      advance();
      advance();
      while (!at(TokenKind::End) && !at(P::RParen))
        if (!accept(P::Comma))
          readGnuAttribute();
      expect(P::RParen, "expected ')' after __attribute__((...))");
      expect(P::RParen, "expected ')' after __attribute__((...))");
    }

    // One of them, its name at the current token, and its arguments: `[[gnu::a(...)]]`'s too (parseBracketAttributes).
    void readGnuAttribute()
    {
      uint32_t at0 = pos;
      std::string_view name = atIdent() || at(TokenKind::Keyword) ? spelling() : std::string_view();
      if (name.size() > 4 && name.starts_with("__") && name.ends_with("__"))
        name = name.substr(2, name.size() - 4);
      advance();
      if (name == "aligned" || name == "align")
      {
        Expr* alignment = nullptr;
        if (accept(P::LParen))
        {
          alignment = parseExpression();
          expect(P::RParen, "expected ')' after __attribute__((aligned(...)))");
        }
        else
          alignment = biggestAlignment(at0);
        pendingAlignment = alignment;
        pendingGnuAlignment = alignment;
        return;
      }
      if (name == "target" && at(P::LParen))
      {
        // its string literals joined (`target("sse4.1")`, clang's headers' `__target__("avx2")`)
        uint32_t open = pos;
        advance();
        std::string text;
        while (at(TokenKind::String))
        {
          std::string_view s = spelling();
          if (s.size() < 2 || s.front() != '"' || s.back() != '"' || s.find('\\') != std::string_view::npos)
            break;
          text += s.substr(1, s.size() - 2);
          advance();
        }
        if (!at(P::RParen) || text.empty())
        {
          errorAt(at0, "GCC's target attribute takes string literals without escapes: `target(\"sse4.1,avx2\")`");
          pos = open;
          skipBalanced();
          return;
        }
        advance();
        pendingGnuTarget = symbols.intern(text);
        return;
      }
      if (name == "packed")
        pendingGnuPacked = true;
      else if (name == "mode")
      {
        pendingGnuMode = true;
        // (the mode by its name, with or without its underscores: word, unwind_word, pointer and DI are 8 bytes on every
        // target kpp builds for, x86-64's and arm64's)
        std::string_view mode = at(P::LParen) && atIdent(1) ? spelling(1) : std::string_view();
        if (mode.size() > 4 && mode.starts_with("__") && mode.ends_with("__"))
          mode = mode.substr(2, mode.size() - 4);
        pendingGnuModeEightBytes = mode == "word" || mode == "unwind_word" || mode == "pointer" || mode == "DI";
      }
      else if (name == "noreturn")
        pendingAttributes |= ATTR_NoReturn;
      else if (name == "noinline")
        pendingAttributes |= ATTR_NoInline;
      else if (name == "returns_twice")
        pendingGnuReturnsTwice = true;
      else if (name == "weak")
        pendingGnuWeak = true;
      else if (name == "constructor" && isKpp())
      {
        pendingGnuConstructor = true;
        if (at(P::LParen))
          errorAt(at0, "GCC's constructor attribute with a priority is not supported: such a function runs at startup before its file's globals are built");
      }
      else if (isKpp() && (name == "destructor" || name == "cleanup" || name == "init_priority" || name == "naked" || name == "alias" || name == "ifunc" ||
                           name == "weakref"))
        errorAt(at0, name == "destructor"      ? "GCC's destructor attribute is not supported: std::atexit gives the program's end a function to call"
                     : name == "cleanup"       ? "GCC's cleanup attribute is not supported: a class's destructor does what a variable's end is to do"
                     : name == "init_priority" ? "GCC's init_priority attribute is not supported: a file's globals are built in the order of their definitions"
                     : name == "naked"         ? "GCC's naked attribute is not supported"
                                               : "GCC's alias, ifunc and weakref attributes, by which a function has another's code, are not supported");
      else if (name == "vector_size" && isC())
        sawVectorSize = true;
      else if (name == "vector_size" && isKpp())
        errorAt(at0, "GCC's vector_size attribute is not supported: kpp's SIMD types are the compiler's own (__m128, __m128i, __m128d)");
      if (at(P::LParen))
        skipBalanced();
    }

    // GCC's largest alignment, which `__attribute__((aligned))` without a value gives (glibc's pthread.h: `}
    // __pthread_unwind_buf_t __attribute__ ((__aligned__))`): __BIGGEST_ALIGNMENT__, 16 on every target kpp builds for
    // (x86-64 and arm64, Windows' too), written as sizeof(long long) + sizeof(long long), which no target changes.
    Expr* biggestAlignment(uint32_t start)
    {
      auto longLong = [&]
      {
        BuiltinType* t = node<BuiltinType>(start);
        t->keyword = Kw::int_;
        t->longCount = 2;
        SizeofExpr* s = node<SizeofExpr>(start);
        s->sizeofKind = Kw::sizeof_;
        s->type = t;
        return s;
      };
      BinaryExpr* e = node<BinaryExpr>(start);
      e->lhs = longLong();
      e->rhs = longLong();
      e->op = uint32_t(P::Plus);
      e->isKeyword = false;
      return e;
    }

    // ALL_CAPS macro used as a specifier before a declaration, e.g. `FORCE_INLINE int f()` or
    // `KPP_API(dll) class X`. Returns true if something was skipped. typeBefore: the declaration's type stands before it.
    bool skipMacroSpecifier(bool typeBefore = false)
    {
      if (isC() || isKpp())
        return false; // preprocessed C and kpp: there are no macros to guess at (in kpp, `F(x) int y = 2;` is a call without its ';')
      // (a function-like macro of nothing whatever its case, ParsedFile::nothingFunctionMacros: taken where a declaration
      // follows its arguments, below)
      if (!atMacroName() && !(atIdent() && out.isMacroOf(out.nothingFunctionMacros, spelling(), tok().offset) && at(P::LParen, 1)))
        return false;
      // Never the class's own name.
      if (tok().id == currentClassName)
        return false;
      // A macro of specifier words of the C++ the converter reads (ParsedFile::specifierMacros: each of its definitions is
      // such words, attributes or nothing) is passed over whatever follows it, as no guess is made of what it is: Cycles'
      // `ccl_device_forceinline ccl_global float *f(`, two of them before the type, glog's `GOOGLE_GLOG_DLL_DECL
      // std::ostream& operator<<(`, fast_float's `fastfloat_really_inline FASTFLOAT_CONSTEXPR20 bool` (until 2026-12-08
      // the first was read as a type, the second as the name it declared, and the parse lost there).
      if (out.isMacroOf(out.specifierMacros, spelling(), tok().offset))
      {
        advance();
        return true;
      }
      // MACRO before a constructor or destructor, which no type stands before: in its class (`FORCE_INLINE Vector3(Scalar
      // x)`, `MACRO ~Vector3()`) or outside it (`MACRO Vector3::Vector3(`, `MACRO Vector3::~Vector3(`). Bullet's
      // `SIMD_FORCE_INLINE btVector3(...)` was a member function named like its class returning SIMD_FORCE_INLINE, no
      // constructor, and so never implicit.
      if ((currentClassName != UINT32_MAX && ((atIdent(1) && tok(1).id == currentClassName && at(P::LParen, 2)) ||
                                              (at(P::Tilde, 1) && atIdent(2) && tok(2).id == currentClassName && at(P::LParen, 3)))) ||
          (atIdent(1) && at(P::ColonColon, 2) &&
           ((atIdent(3) && tok(3).id == tok(1).id && at(P::LParen, 4)) || (at(P::Tilde, 3) && atIdent(4) && tok(4).id == tok(1).id && at(P::LParen, 5)))))
      {
        advance();
        return true;
      }
      // MACRO(...) followed by something that starts a declaration.
      if (at(P::LParen, 1))
      {
        uint32_t save = pos;
        advance();
        skipBalanced();
        // (after a type, a member function named in capitals, whose `const`, `override` or `final` follows its parameters:
        // Chaos' `const FSolverVec3& DP() const { return State.DP; }`, Unreal's `int32 DDX(int32 X) override {...}`. Until
        // 2026-12-22 a macro there too, "the declaration declares nothing", and the parse lost the rest of the class)
        bool function = typeBefore && (at(Kw::const_) || at(Kw::volatile_) || (atIdent() && (spelling() == "override" || spelling() == "final")));
        if (!function && (atIdent() || (at(TokenKind::Keyword) && isDeclStartKeyword(Kw(tok().id))) || at(P::Tilde) || at(P::ColonColon)))
          return true;
        restore(save);
        return false;
      }
      // MACRO followed by a keyword, or by an identifier that is itself followed by a type-like
      // continuation (`MACRO Foo x`, `MACRO Foo* x`). `ETA getETA(` and `ID id;` are types, not macros.
      // A name before `const` or `volatile` is a type's east const (`U32 const x`, `Box const* p`)
      // unless a type follows the qualifier (`MACRO const Foo* x`, `MACRO const int x`, OpenSSL's `OSSL_DEPRECATEDIN_3_0 const
      // struct rsa_st *EVP_PKEY_get0_RSA(...)`).
      bool qualifier = at(Kw::const_, 1) || at(Kw::volatile_, 1);
      bool typeAfterQualifier = (atIdent(2) && (atIdent(3) || at(P::Star, 3) || at(P::Amp, 3) || at(P::AndAnd, 3) || at(P::ColonColon, 3) || at(P::Less, 3))) ||
                                (at(TokenKind::Keyword, 2) && isBuiltinTypeKeyword(Kw(tok(2).id))) || at(Kw::struct_, 2) || at(Kw::union_, 2) ||
                                at(Kw::enum_, 2) || at(Kw::class_, 2);
      // (`UTF32CHAR operator*() const`, Unreal's Utf8Iterator.h: the return type of an operator
      // function, which a macro before a conversion function, `MACRO operator bool()`, is not; nor
      // one after a type, the game's SSE.hpp `int32x4& VCALL operator+=(int32x4 right)`)
      // (`__forceinline UTF32CHAR operator*()`: MSVC's specifier words are no type)
      bool afterType = (atIdent(-1) && spelling(-1).substr(0, 2) != "__") || at(P::Greater, -1) || at(P::Shr, -1) || at(P::Star, -1) || at(P::Amp, -1) || at(P::AndAnd, -1) ||
                       (at(TokenKind::Keyword, -1) && isBuiltinTypeKeyword(Kw(tok(-1).id)));
      bool operatorFunction = at(Kw::operator_, 1) && at(TokenKind::Punctuator, 2) && !afterType;
      if (at(TokenKind::Keyword, 1) && isDeclStartKeyword(Kw(tok(1).id)) && (!qualifier || typeAfterQualifier) && !operatorFunction)
      {
        advance();
        return true;
      }
      // (and before the return type of an operator function, `MACRO Foo operator-(const Foo& a)`: Cycles' `ccl_device_inline
      // float2 operator-(const float2 &a)`, until 2026-12-08 a declaration of float2 of the type ccl_device_inline, the
      // parse lost at `operator`, 215 of the parse errors of Blender's conversion)
      if (atIdent(1) && (atIdent(2) || at(P::Star, 2) || at(P::Amp, 2) || at(P::AndAnd, 2) || at(Kw::operator_, 2) ||
                         (at(P::Less, 2) && nameFollowsTemplateArguments(2))))
      {
        advance();
        return true;
      }
      // (and before another macro that a keyword starting a declaration follows, or its arguments: json.hpp's
      // `JSON_HEDLEY_RETURNS_NON_NULL JSON_HEDLEY_CONST static const char* token_type_name(` and
      // `JSON_HEDLEY_WARN_UNUSED_RESULT JSON_HEDLEY_DEPRECATED_FOR(3.8.0, parse(ptr, ptr + len)) static basic_json parse(`,
      // attributes on Linux; until 2026-12-08 the first was read as a type, the second as the name it declared, and the
      // parse lost there. Not before a name: a list of X-macro uses, Blender's `SOCKET_VALUE_SINGLE_TYPES
      // SOCKET_VALUE_FIELD_TYPES DEFINE_TYPE(GField)`, is no declaration's specifiers; nor before arguments that `const`
      // follows, a member function's (`RESULT GET_VALUE(int) const;`).)
      if (atMacroName(1))
      {
        uint32_t save = pos;
        advance();
        advance();
        bool arguments = at(P::LParen);
        if (arguments)
          skipBalanced();
        bool declaration = at(TokenKind::Keyword) && isDeclStartKeyword(Kw(tok().id)) &&
                           !(arguments && (at(Kw::const_) || at(Kw::volatile_)));
        restore(save);
        if (declaration)
        {
          advance();
          return true;
        }
      }
      return false;
    }

    // Whether a declarator follows the template arguments that open at `ahead` (a `<`), and the
    // qualified name they may continue: `MACRO Box<T> x` and `MACRO Box<T>::Item x` are a macro before
    // a template type, while `SIZE_T Size<Variant<Ts...>> = 2;` is a type before a variable template's
    // specialisation (Unreal's TVariantMeta.h) and `SIZE_T Tree<T>::size() const` one before a member
    // defined outside its class template (DirectoryTree.h): what follows the name is `=`, `;`, `(` or
    // `[`. Unbalanced to the end of the statement: as before, a macro.
    bool nameFollowsTemplateArguments(int ahead) const
    {
      int i = ahead;
      for (;;)
      {
        if (at(P::Less, i))
        {
          int depth = 0;
          do
          {
            if (at(P::Less, i))
              ++depth;
            else if (at(P::Greater, i))
              --depth;
            else if (at(P::Shr, i))
              depth -= 2;
            else if (at(P::Semi, i) || at(P::LBrace, i) || at(TokenKind::End, i))
              return true;
            ++i;
          } while (depth > 0);
          if (depth < 0)
            return true;
        }
        if (!at(P::ColonColon, i))
          break;
        // `Tree<T>::size`, `Tree<T>::Node<U>`, `Tree<T>::Node::size`, `Tree<T>::~Tree`
        ++i;
        if (at(P::Tilde, i))
          ++i;
        if (!atIdent(i))
          return true;
        ++i;
      }
      return !(at(P::Assign, i) || at(P::Semi, i) || at(P::LParen, i) || at(P::LBracket, i));
    }

    // --- names ---

    // Parses `a::b<args>::c`. In type context template arguments are always attempted; in
    // expression context they are only accepted when the token after '>' makes a template-id
    // plausible.
    bool parseQualifiedName(QualifiedName& name, bool typeContext, bool allowSpecial = true)
    {
      size_t partMark = partScratch.size();
      std::vector<NamePart>& parts = partScratch;
      name.global = accept(P::ColonColon);
      for (;;)
      {
        skipAttributes();
        NamePart part;
        if (accept(Kw::template_))
        {
        }
        if (atIdent())
        {
          part.symbol = tok().id;
          advance();
        }
        else if (allowSpecial && at(P::Tilde) && atIdent(1))
        {
          part.special = 1;
          advance();
          part.symbol = tok().id;
          advance();
        }
        else if (allowSpecial && at(Kw::operator_))
        {
          advance();
          if (!parseOperatorName(part))
          {
            parts.resize(partMark);
            return false;
          }
        }
        else if (at(Kw::decltype_) && at(P::LParen, 1) && !parts.empty())
        {
          // `A::decltype(x)::b` is weird but legal; treat as unresolved component.
          advance();
          skipBalanced();
          part.symbol = UINT32_MAX;
        }
        else
        {
          parts.resize(partMark);
          return false;
        }
        // `~Vector<int>`: the arguments name the class, the destructor needs none; `runTest.operator()<CraftingMachine>(name)`:
        // an operator function template's own (a conversion operator's type took any already).
        if (part.special <= 2 && at(P::Less))
        {
          if (!(parts.size() == partMark && atTemplateValueName()))
            tryParseTemplateArgs(part, typeContext);
          else if (!isKpp() && !isC())
            out.constantComparisons.push_back(uint32_t(pos));
        }
        parts.push_back(part);
        parts.back().qualifies = at(P::ColonColon);
        if (at(P::ColonColon) && !at(P::Star, 1) && (atIdent(1) || at(P::Tilde, 1) || at(Kw::operator_, 1) || at(Kw::template_, 1)))
        {
          advance();
          continue;
        }
        break;
      }
      name.parts.count = uint32_t(parts.size() - partMark);
      name.parts.data = arena.array(parts.data() + partMark, name.parts.count);
      parts.resize(partMark);
      return true;
    }

    bool parseOperatorName(NamePart& part)
    {
      part.special = 2;
      // (`operator ::time_t()`: a conversion to a type named from the outermost namespace, no operator)
      if (at(TokenKind::Punctuator) && !at(P::ColonColon))
      {
        P p = P(tok().id);
        if (p == P::LParen && at(P::RParen, 1))
        {
          part.opToken = uint32_t(P::LParen);
          advance();
          advance();
          return true;
        }
        if (p == P::LBracket && at(P::RBracket, 1))
        {
          part.opToken = uint32_t(P::LBracket);
          advance();
          advance();
          return true;
        }
        part.opToken = tok().id;
        advance();
        return true;
      }
      if (at(Kw::new_) || at(Kw::delete_))
      {
        // An allocation or deallocation function, `operator new`, `operator delete[]`: a function
        // named by its spelling (one name of its own each, found by lookup as any function's is:
        // `::operator new(n)`, a class's own that a new-expression calls).
        std::string spelled = at(Kw::new_) ? "operator new" : "operator delete";
        advance();
        if (at(P::LBracket) && at(P::RBracket, 1))
        {
          spelled += "[]";
          advance();
          advance();
        }
        part.special = 0;
        part.symbol = symbols.intern(spelled);
        return true;
      }
      if (at(TokenKind::String))
      {
        // A literal operator, `operator"" _km` or `operator""_km`: a function named `operator""_km`
        // (a name of its own per suffix, which a literal with that suffix calls: userLiteral). The
        // standard library's `operator""sv` and `operator""s` too, whose suffix the literal's token
        // holds: a program's suffix not starting with '_' is an error, as C++ reserves it for the
        // standard library ([over.literal] 8), and a literal with it calls the library's
        // (standardLiteral).
        uint32_t literal = pos;
        std::string suffix(literalSuffix(tok()));
        advance();
        if (suffix.empty() && atIdent())
        {
          suffix = spelling();
          advance();
        }
        if (suffix.empty())
        {
          part.opToken = 0;
          return true;
        }
        if (suffix[0] != '_' && !out.isLibrary && !roles) // (format mode reads the library's files as a program's)
          errorAt(literal, keptMessage("operator\"\"" + suffix + ": a literal suffix that does not start with '_' is the standard "
                                       "library's (C++ reserves it, [over.literal] 8): name it _" + suffix));
        part.special = 0;
        part.symbol = symbols.intern("operator\"\"" + suffix);
        return true;
      }
      // Conversion operator: operator Type
      part.special = 3;
      part.convType = parseType(false);
      if (!part.convType)
      {
        error("expected operator name");
        return false;
      }
      return true;
    }

    // Past a name: whether it is a constant parameter of a template being parsed (or a type parameter after a concept's
    // name, which the parse does not tell from one) or a constant of a block being parsed, named alone: no member after a `.`
    // or `->`, no `::` before it. It is no template, so a `<` after it opens no arguments: `std::conditional_t<Index < 0,
    // Argument<void>, std::conditional_t<...>>` (whose inner list took the
    // outer one's `>` and which was "expected ';' (at '<')" until 2026-12-22), and `Helper<Next < Count ? Next : 0, Count>::sum()`
    // after `constexpr int32 Next = At + 1;` ("'Helper' is a type, not a value" until
    // 2026-12-28).
    bool atTemplateValueName() const
    {
      return atIdent(-1) && !(at(P::Dot, -2) || at(P::Arrow, -2) || at(P::ColonColon, -2) || at(Kw::template_, -2)) &&
             std::find(templateValueNames.begin(), templateValueNames.end(), tok(-1).id) != templateValueNames.end();
    }

    // Template argument heuristics: see parseQualifiedName.
    // A template argument as parsed that no expression is written as: a type keyword, `const`, a
    // pointer, reference, array or function type, `decltype(...)`, `typename X` (a pack of one).
    // kpp's names of the number types (design.md 13), built-in names the parser knows as types:
    // `(usize)-1` is a cast and `pi_v<f32> * x` a template's id, as with `size_t` and `float`.
    static bool isKppNumberName(std::string_view s)
    {
      if (s == "usize")
        return true;
      if (s.size() < 2 || s.size() > 3 || (s[0] != 'u' && s[0] != 'i' && s[0] != 'f'))
        return false;
      std::string_view bits = s.substr(1);
      return s[0] == 'f' ? bits == "32" || bits == "64" : bits == "8" || bits == "16" || bits == "32" || bits == "64";
    }

    // A name only a type has, which no declaration needs to tell: C's sized integers' (`size_t`, `uint32_t`) and kpp's
    // own numbers' (design.md 13: `(usize)-1` as `(size_t)-1`).
    static bool isNumberTypeName(std::string_view s)
    {
      return s == "size_t" || s == "ptrdiff_t" || s == "intptr_t" || s == "uintptr_t" || s.starts_with("__int") ||
             ((s.starts_with("int") || s.starts_with("uint")) && s.ends_with("_t")) || isKppNumberName(s);
    }

    static bool typeOnlyArgument(Node* n)
    {
      if (!n)
        return false;
      switch (n->kind)
      {
        case NodeKind::BuiltinType: case NodeKind::PointerType: case NodeKind::LRefType: case NodeKind::RRefType:
        case NodeKind::ConstType: case NodeKind::DecltypeType: case NodeKind::MemberPointerType:
          return true;
        case NodeKind::ArrayType: return !static_cast<ArrayType*>(n)->asIndex; // `table[2]` may be an index
        case NodeKind::FunctionType: // `gcd(N, M)` may be a call (`bool(flag)`, a built-in type's cast, decides as a type did)
          return !static_cast<FunctionType*>(n)->asCall || static_cast<FunctionType*>(n)->asCall->kind == NodeKind::FunctionalCastExpr;
        case NodeKind::NamedType: return static_cast<NamedType*>(n)->typename_ || static_cast<NamedType*>(n)->elaborated;
        case NodeKind::PackType: return typeOnlyArgument(static_cast<PackType*>(n)->pattern);
        default: return false;
      }
    }

    void tryParseTemplateArgs(NamePart& part, bool typeContext)
    {
      uint32_t save = pos;
      size_t mark = scratch.size();
      bool savedRecovery = inRecovery;
      size_t savedDiagnostics = out.diagnostics.size();
      size_t errorsBefore = allErrors.size();
      advance(); // '<'
      bool ok = true;
      bool sawLogical = false;
      if (!at(P::Greater) && !at(P::Shr))
      {
        for (;;)
        {
          Node* arg = parseTemplateArgument(sawLogical);
          if (!arg)
          {
            ok = false;
            break;
          }
          scratch.push_back(arg);
          if (accept(P::Ellipsis) && arg->kind != NodeKind::PackType)
          {
            // `isSame<Args...>`: the argument is the pack's expansion; `IndexSequence<(I * 2)...>` an expression's, its
            // pattern an expression (convertType's PackType takes each element's constant). Until 2026-12-02 the `...`
            // after an expression was read and dropped: the argument was the expression of the whole pack, no constant,
            // and the class no type, silently (spec templates/expression_expanded_in_template_arguments).
            PackType* pack = node<PackType>(arg->token);
            pack->pattern = static_cast<Type*>(arg);
            scratch.back() = pack;
          }
          if (accept(P::Comma))
            continue;
          break;
        }
      }
      size_t splitsBefore = splits.size();
      bool insideArguments = noGreater; // (where the `<` is: inside another list's argument, whose `>` the rest of a `>>` may be)
      uint32_t closeAt = pos;
      if (ok && !acceptTemplateClose())
        ok = false;
      // The list's `>` the first half of a `>>` (or `>>=`): `x < y >> 2`.
      bool closedBySplit = ok && splits.size() > splitsBefore;
      bool ambiguousShift = false, logical = false;
      if (ok && !typeContext)
      {
        // In expression context, `a < b > c` style ambiguities are resolved towards comparison
        // unless the continuation only makes sense for a template-id.
        // (`Binary{make<E, Args...>}`, `c ? f<A> : g<B>`: no comparison ends before `}` or `:`.)
        bool plausible = at(P::LParen) || at(P::LBracket) || at(P::ColonColon) || at(P::LBrace) || at(P::RParen) || at(P::Comma) ||
                         at(P::Greater) || at(P::Semi) || at(P::RBracket) || at(P::Dot) || at(P::Arrow) ||
                         at(P::Ellipsis) || at(P::Shr) || at(P::RBrace) || at(P::Colon) || at(TokenKind::End);
        // (and an operator before a fold's `...`, `(count<Ts> + ...)`, Unreal's StructuredLog.h: binary there)
        bool binaryOnly = at(P::EqEq) || at(P::NotEq) || at(P::AndAnd) || at(P::OrOr) || at(P::Question) ||
                          at(P::Slash) || at(P::Percent) || at(P::Pipe) || at(P::Caret) || at(P::Assign) ||
                          at(P::Less) || at(P::LessEq) || at(P::GreaterEq) || at(P::Shl) || at(P::Spaceship) || at(P::Elvis) ||
                          at(P::PlusAssign) || at(P::MinusAssign) || at(P::StarAssign) || at(P::SlashAssign) ||
                          at(P::PercentAssign) || at(P::AmpAssign) || at(P::PipeAssign) || at(P::CaretAssign) ||
                          at(P::ShlAssign) || at(P::ShrAssign) ||
                          at(P::DotStar) || at(P::ArrowStar) || at(P::SafeArrow) ||
                          // (`counted<T>++;`: a prefix one has its operand after it)
                          ((at(P::PlusPlus) || at(P::MinusMinus)) &&
                           (at(P::Semi, 1) || at(P::RParen, 1) || at(P::Comma, 1) || at(P::RBracket, 1))) ||
                          (at(TokenKind::Punctuator) && at(P::Ellipsis, 1) && at(P::RParen, 2));
        if (inRequires)
          plausible = true, sawLogical = false;
        // An argument that can only be a type (`pi_v<float> * x`, `v<const T*> - 1`): `<` cannot be
        // a comparison, so the arguments are a template-id's whatever follows.
        bool typeOnly = false;
        for (size_t i = mark; i < scratch.size(); ++i)
          typeOnly = typeOnly || typeOnlyArgument(scratch[i]) || scratch[i]->kind == NodeKind::PackType || // nor is `b...` compared
                     (scratch[i] && scratch[i]->kind == NodeKind::NamedType && static_cast<NamedType*>(scratch[i])->name.parts.size() == 1 &&
                      !static_cast<NamedType*>(scratch[i])->name.parts[0].hasTemplateArgs && isKppNumberName(spelling(toks[scratch[i]->token])));
        // (C++ input: `Condition<(a == b) && (c == d)>::test()`, whose arguments C++ reads by the template's name: a `<`
        // written against a name, as a template's is and a comparison's hardly, and a `>` before `::` and a name, which hardly
        // compares with a global. The converter writes the parentheses that kpp's own reading asks for.)
        bool logicalList = sawLogical && !isKpp() && !isC() && at(P::ColonColon) && atIdent(1) && save > 0 &&
                           toks[save].offset == toks[save - 1].offset + toks[save - 1].length;
        if (binaryOnly || typeOnly)
          ok = true;
        else if (!plausible || (sawLogical && !logicalList))
          ok = false;
        // (C++ input: arguments that do not parse make no template-id, and the `<` is a comparison, as C++'s name lookup
        // finds: OpenTTD's landscape.cpp, `x + y < (int)TILE_SIZE ? (TILE_SIZE - x - y) >> 1 : ...`, whose conditional
        // the `>>` cut short as an argument, "expected ':' in conditional". kpp's own sources keep their errors.)
        else if (!isKpp() && allErrors.size() > errorsBefore)
          ok = false;
        // `x < y >> 2` reads two ways, C++'s comparison with a shift and the template-id `x<y> > 2`:
        // an error naming both, as a chained comparison is, never a guess (design.md 22, kovarex
        // 2026-11-05: "Yes, rule 3"). Not when the arguments can only be types (`v<const T*>> 1`),
        // nor where the rest of the `>>` closes an enclosing list (`Vector<Vector<int>>` in a type,
        // `EnableIf<!isSame<A, B> && !isSame<C, D>>>`: the `<` inside another list's argument).
        // kpp's own sources only: the converter's C++ input keeps its reading (it parenthesizes).
        if (ok && closedBySplit && !typeOnly && !inRequires && !insideArguments && isKpp())
        {
          ok = false;
          ambiguousShift = true;
        }
        logical = logicalList && !typeOnly;
      }
      if (!ok)
      {
        restore(save);
        scratch.resize(mark);
        inRecovery = savedRecovery;
        out.diagnostics.resize(savedDiagnostics);
        if (ambiguousShift)
          out.diagnostics.push_back({save, "`a < b >> c` reads two ways: write `a < (b >> c)` to compare with a shift, or `a<b> > c` for a template-id (design.md 22)"});
        return;
      }
      part.hasTemplateArgs = true;
      part.templateArgs = makeSpan<Node*>(mark);
      noteRole(save, FormatTemplateOpen);
      noteRole(closeAt, FormatTemplateClose);
      if (dialect == Dialect::Cpp)
        out.templateLists.push_back({save, closeAt, logical});
    }

    // Whether e is `x[]` or an index of it, `x[][4]`.
    static bool indexesNothing(const Expr* e)
    {
      for (; e && e->kind == NodeKind::IndexExpr; e = static_cast<const IndexExpr*>(e)->base)
        if (static_cast<const IndexExpr*>(e)->args.empty())
          return true;
      return false;
    }

    Node* parseTemplateArgument(bool& sawLogical)
    {
      // Try a type first; if what follows is not a valid continuation, parse an expression.
      uint32_t save = pos;
      size_t mark = scratch.size();
      size_t savedDiagnosticsForArg = out.diagnostics.size();
      // (and the errors of the readings tried and dropped, which allErrors keeps too: in the C++ the converter reads, an
      // error inside a list makes its `<` a comparison (tryParseTemplateArgs), and a function type's reading as a call,
      // `void(FRHICommandListImmediate&)` an expression lost at the `)`, made the list around it one: Unreal's
      // RenderingThread.cpp `case FRenderCommandFunctionVariant::IndexOfType<TUniqueFunction<void(FRHICommandListImmediate&)>>():`
      // was "expected expression" until 2026-12-20)
      size_t savedErrorsForArg = allErrors.size();
      // `Holder<offsetof(S, b)>`: an expression, never the function type it also reads as (until 2026-12-21 that type,
      // "'offsetof' is not declared").
      if (atIdent() && at(P::LParen, 1) && (spelling() == "__builtin_offsetof" || (!isC() && spelling() == "offsetof")))
        return parseExpressionNoGreater(sawLogical);
      if (Type* t = parseType())
      {
        // (Not at `>=`, which ends no list: a type followed by it is the start of a comparison, `Flag<N >= 2>`,
        // `BoolType<IsConst<CT>::Value >= IsConst<T>::Value>` (RapidJSON's meta.h), read as an expression below.)
        if (at(P::Comma) || at(P::Greater) || at(P::Shr) || at(P::ShrAssign) || at(P::Ellipsis))
          return t;
        if (at(P::LParen))
        {
          // Function type `R(Args...)`.
          Declarator d;
          parseFunctionSuffix(d);
          if (!inRecovery && (at(P::Comma) || at(P::Greater) || at(P::Shr) || at(P::ShrAssign)))
          {
            FunctionType* f = node<FunctionType>(t->token);
            f->result = t;
            f->params = d.params;
            f->isConst = (d.flags & DF_Const) != 0;
            f->isNoexcept = (d.flags & DF_Noexcept) != 0;
            f->noexceptCondition = d.noexceptCondition;
            f->isVolatile = (d.flags & DF_Volatile) != 0;
            f->isConst = (d.flags & DF_Const) != 0;
            f->refQualifier = uint8_t(d.refQualifier);
            f->isVariadic = (d.flags & DF_Variadic) != 0;
            // `Frac<gcd(P1::num, P2::num)>`: also read as a call, which the resolver takes when the
            // parameter is a constant (the parser cannot tell a function from a type), and `Pick<bool(flag)>`,
            // `Pick<bool(Traits<T>::Flags & Bit)>` as a built-in type's functional cast. Until 2026-12-14 only the
            // call: the cast was the function type alone (a function taking a `flag`), no constant, and Pick the
            // primary template, silently (Blender's Eigen: ref_selector's `bool(traits<T>::Flags& NestByRefBit)`).
            uint32_t after = pos;
            size_t savedDiagnostics = out.diagnostics.size();
            std::vector<std::pair<uint32_t, Token>> typeSplits = splitsFrom(save);
            std::vector<ParsedFile::TemplateList> typeLists = listsFrom(save);
            restore(save);
            bool logical = false;
            Expr* call = parseExpressionNoGreater(logical);
            if (!inRecovery && pos == after && call && (call->kind == NodeKind::CallExpr || call->kind == NodeKind::FunctionalCastExpr))
              f->asCall = call;
            else
              redoSplits(save, typeSplits, typeLists);
            inRecovery = false;
            out.diagnostics.resize(savedDiagnostics);
            allErrors.resize(savedErrorsForArg);
            restore(after);
            return f;
          }
          inRecovery = false;
          out.diagnostics.resize(savedDiagnosticsForArg);
          allErrors.resize(savedErrorsForArg);
        }
        if (at(P::LBracket))
        {
          // An array type `T[N]`, `int[3]`, `T[]` (a partial specialization's `Kind<T[N]>`): its
          // bounds after the type, as a declarator's are. It was read as an expression, an index of
          // T, so `Kind<T[N]>` matched no array and `Kind<int[3]>` took the primary template.
          // `Take<table[2]>` is also read as an index, which the resolver takes when the parameter
          // is a constant (as `gcd(N, M)` is a call for one).
          size_t savedDiagnostics = out.diagnostics.size();
          Type* array = parseArraySuffixes(t);
          if (!inRecovery && (at(P::Comma) || at(P::Greater) || at(P::Shr) || at(P::ShrAssign) || at(P::Ellipsis)))
          {
            uint32_t after = pos;
            std::vector<std::pair<uint32_t, Token>> typeSplits = splitsFrom(save);
            std::vector<ParsedFile::TemplateList> typeLists = listsFrom(save);
            restore(save);
            bool logical = false;
            Expr* index = parseExpressionNoGreater(logical);
            // (not one without a value in its brackets, `rank<i32[][4]>`, `rank<i32[]>`: an array type's, never a statement's
            // `u[]`. Until 2026-12-22 the first was one: "u[] repeats its statement once per alternative of a typed union".)
            if (!inRecovery && pos == after && index && index->kind == NodeKind::IndexExpr && !indexesNothing(index))
              static_cast<ArrayType*>(array)->asIndex = index;
            else
              redoSplits(save, typeSplits, typeLists);
            inRecovery = false;
            out.diagnostics.resize(savedDiagnostics);
            allErrors.resize(savedErrorsForArg);
            restore(after);
            return array;
          }
          inRecovery = false;
          out.diagnostics.resize(savedDiagnosticsForArg);
          allErrors.resize(savedErrorsForArg);
        }
        // `T::value + 1` or `sizeof(T)` etc.: fall back to expression.
      }
      restore(save);
      scratch.resize(mark);
      // Expressions inside template arguments stop at '>' (no relational operators at top level).
      Expr* e = parseExpressionNoGreater(sawLogical);
      return e;
    }

    // --- types ---

    static bool isBuiltinTypeKeyword(Kw k)
    {
      switch (k)
      {
        case Kw::void_: case Kw::bool_: case Kw::char_: case Kw::char8_t_: case Kw::char16_t_: case Kw::char32_t_:
        case Kw::wchar_t_: case Kw::short_: case Kw::int_: case Kw::long_: case Kw::signed_: case Kw::unsigned_:
        case Kw::float_: case Kw::double_:
          return true;
        default:
          return false;
      }
    }

    // The name of an anonymous class or enumeration that a declaration names (`struct { ... } x;`, an anonymous union's
    // hidden object): the prefix and its number with its tag (numberInFile), unique in the program and the same wherever it
    // is in its file and whatever else its file says, as its name in the code is: a compile server keeps the code of what an
    // edit elsewhere in the file leaves as it was. (Until 2026-12-12 its token and a hash of its file's whole text: any edit
    // of the file named it anew in a build from scratch, where the server's build kept the old name, and
    // --verify-incremental found their code different.)
    std::string anonymousName(const char* prefix, const Decl* d) const { return prefix + numberInFile(d); }

    bool atBuiltinTypeIdent() const
    {
      if (!atIdent())
        return false;
      std::string_view s = spelling();
      return s == "__int64" || s == "__int32" || s == "__int16" || s == "__int8" || s == "size_t" || s == "__m128" ||
             s == "__m128i" || s == "__m256" || s == "__m256i" || s == "__m128d" || s == "__m256d" || s == "__m64";
    }

    // Parses a type (specifier + abstract pointer/reference suffixes, but not declarator names
    // or function/array suffixes). Returns null and restores position if no type starts here.
    Type* parseType(bool allowMacroSkip = true, bool* pack = nullptr)
    {
      DepthGuard guard(*this);
      if (depth > 400)
      {
        error("nesting too deep");
        return nullptr;
      }
      uint32_t start = pos;
      bool isConst = false, isVolatile = false;
      skipAttributes();
      // (a macro before a qualifier and the type it qualifies, Cycles' `ccl_private const Ray *ray`, `MACRO const Foo* x`:
      // the macro goes first, as skipMacroSpecifier reads it, which leaves `U32 const x` a type's east const; until
      // 2026-12-07 a parameter's type ended at the macro, "expected ')' (at 'const')")
      if (allowMacroSkip && (at(Kw::const_, 1) || at(Kw::volatile_, 1)))
        skipMacroSpecifier();
      for (;;)
      {
        if (accept(Kw::const_))
          isConst = true;
        else if (accept(Kw::volatile_))
          isVolatile = true;
        else if (atIdent() && spelling() == "__restrict")
          advance();
        // (and a macro of specifier words or of nothing after the qualifier, before the type it qualifies: Cycles'
        // `const ccl_private void *fresnel_` and `const ccl_global KernelFilmConvert *ccl_restrict kfilm_convert`, ccl_private
        // and ccl_global macros of nothing; until 2026-12-14 the macro was read as the type and the parse lost at the
        // parameter, "expected parameter type", and the function's body was not converted)
        else if ((isConst || isVolatile) && atSpecifierMacro())
          skipSpecifierMacro();
        else
          break;
      }
      Type* type = nullptr;
      // `typename decltype(t.make())::made`: the keyword before a decltype-specifier's nested name says what it does
      // without it (until 2026-11-10 "expected trailing return type", D's battery).
      if (at(Kw::typename_) && at(Kw::decltype_, 1))
        advance();
      // `typename a.type::IDType` of a for constexpr descriptor a: the keyword says what it says before decltype.
      if (at(Kw::typename_) && atIdent(1) && at(P::Dot, 2) && atIdent(kwTypeMember, 3) &&
          std::find(descriptorNames.begin(), descriptorNames.end(), tok(1).id) != descriptorNames.end())
        advance();
      uint32_t typeToken = pos;
      if (at(TokenKind::Keyword) && isBuiltinTypeKeyword(Kw(tok().id)))
      {
        BuiltinType* b = node<BuiltinType>(pos);
        b->keyword = Kw::int_;
        b->ofC = isC();
        bool any = false;
        while (at(TokenKind::Keyword) && isBuiltinTypeKeyword(Kw(tok().id)))
        {
          Kw k = Kw(tok().id);
          if (k == Kw::long_)
            ++b->longCount;
          else if (k == Kw::unsigned_)
            b->isUnsigned = true;
          else if (k == Kw::signed_)
            b->isSigned = true;
          else if (k != Kw::int_)
            b->keyword = k; // (`int` is the default: `short int` and `int short` are short)
          any = true;
          advance();
        }
        (void)any;
        if (atIdent())
        {
          // MSVC's `unsigned __int64` and friends fold into the builtin type.
          std::string_view s = spelling();
          if (s == "__int64" || s == "__int32" || s == "__int16" || s == "__int8")
          {
            b->keyword = s == "__int64" ? Kw::long_ : s == "__int32" ? Kw::int_ : s == "__int16" ? Kw::short_ : Kw::char_;
            b->longCount = s == "__int64" ? 2 : 0; // (MSVC's __int8 is char, as `unsigned __int8` is unsigned char)
            advance();
          }
        }
        type = b;
      }
      else if (atDescriptorType())
      {
        // `a.type` for a for constexpr descriptor a: read as `decltype(a.type)`, the type checker
        // giving a descriptor's `type` member the alternative's (or member's) type.
        DecltypeType* d = node<DecltypeType>(typeToken);
        NameExpr* base = node<NameExpr>(pos);
        NamePart basePart;
        basePart.symbol = tok().id;
        base->name.parts = makeSpanOf(std::vector<NamePart>{basePart});
        advance();
        MemberExpr* m = node<MemberExpr>(pos);
        m->base = base;
        m->op = P::Dot;
        advance();
        NamePart typePart;
        typePart.symbol = kwTypeMember;
        m->member.parts = makeSpanOf(std::vector<NamePart>{typePart});
        advance();
        d->expr = m;
        type = d;
        // `a.type::IDType`: the rest of the name inside the class a.type is, as after `decltype(x)` (coordinator,
        // 2026-11-25: `typename a.type::IDType` and `decltype(a.type::baseID)` were "a type the compiler could not
        // resolve" in IDButton<ChatIconID>::createToolTip).
        if (at(P::ColonColon) && atIdent(1))
        {
          NamedType* n = node<NamedType>(typeToken);
          QualifiedName rest;
          advance();
          if (!parseQualifiedName(rest, true, false))
            return nullptr;
          n->name = rest;
          n->name.typeQualifier = d;
          type = n;
        }
      }
      else if (atIndexedDescriptorType())
      {
        // `members(T)[i].type`: read as `decltype(members(T)[i].type)`, as `m.type` is above.
        DecltypeType* d = node<DecltypeType>(typeToken);
        d->expr = parsePostfix(parsePrimary());
        type = d;
      }
      else if (atBuiltinTypeIdent())
      {
        NamedType* n = node<NamedType>(pos);
        NamePart part;
        part.symbol = tok().id;
        advance();
        n->name.parts = makeSpanOf(std::vector<NamePart>{part});
        type = n;
      }
      else if (at(Kw::auto_))
      {
        AutoType* a = node<AutoType>(pos);
        advance();
        type = a;
      }
      else if (at(Kw::decltype_) && at(P::LParen, 1))
      {
        advance();
        advance();
        if (at(Kw::auto_) && at(P::RParen, 1))
        {
          advance();
          advance();
          AutoType* a = node<AutoType>(typeToken);
          a->isDecltypeAuto = true;
          type = a;
        }
        else
        {
          DecltypeType* d = node<DecltypeType>(typeToken);
          d->expr = parseExpression();
          if (!expect(P::RParen, "expected ')' after decltype"))
            return nullptr;
          type = d;
          // decltype(x)::member: the rest of the name inside the class decltype gives.
          if (at(P::ColonColon) && atIdent(1))
          {
            NamedType* n = node<NamedType>(typeToken);
            QualifiedName rest;
            advance();
            if (!parseQualifiedName(rest, true, false))
              return nullptr;
            n->name = rest;
            n->name.typeQualifier = d;
            type = n;
          }
        }
      }
      else
      {
        bool typename_ = accept(Kw::typename_);
        bool elaborated = false;
        Kw key = Kw::class_;
        if (at(Kw::class_) || at(Kw::struct_) || at(Kw::union_) || at(Kw::enum_))
        {
          // Elaborated type specifier `struct X`.
          elaborated = !at(Kw::enum_);
          key = at(Kw::struct_) ? Kw::struct_ : at(Kw::union_) ? Kw::union_ : Kw::class_;
          advance();
          accept(Kw::class_); // enum class
          accept(Kw::struct_);
          skipAttributes();
        }
        if (allowMacroSkip)
          skipMacroSpecifier();
        if (!atIdent() && !at(P::ColonColon))
        {
          pos = start;
          return nullptr;
        }
        NamedType* n = node<NamedType>(pos);
        n->typename_ = typename_;
        n->elaborated = elaborated;
        if (!parseQualifiedName(n->name, true, false))
        {
          pos = start;
          return nullptr;
        }
        type = n;
        if (elaborated && isC())
          out.tagNames.insert(n->name.parts[0].symbol);
        // (the class it declares where none is found, outside a function body: GlobalScope::finishIndex)
        if (elaborated && !isC() && !insideFunction() && n->name.parts.size() == 1 && !n->name.global && !n->name.typeQualifier &&
            !n->name.parts[0].hasTemplateArgs)
          out.elaboratedNames.push_back({n, currentParent, key});
        if (!typename_ && !elaborated && at(Kw::auto_))
        {
          // `Integral auto`, `SameAs<int> auto` (C++20's constrained placeholder): the concept on the
          // `auto`, a parameter's invented template parameter's type-constraint (inventAutoParams).
          AutoType* a = node<AutoType>(pos);
          advance();
          a->constraint = n;
          type = a;
        }
      }
      // Trailing cv-qualifiers.
      for (;;)
      {
        if (accept(Kw::const_))
          isConst = true;
        else if (accept(Kw::volatile_))
          isVolatile = true;
        else
          break;
      }
      if (isConst || isVolatile)
      {
        ConstType* c = node<ConstType>(typeToken);
        c->inner = type;
        c->isVolatile = isVolatile;
        c->isConst = isConst;
        type = c;
      }
      return bareTypeDepth == depth ? type : parseTypeSuffixes(type, pack);
    }

    // Whether the `^` at pos ends a type (`T^`, design.md "T^") rather than being exclusive or: what
    // follows it cannot start an operand. An identifier may follow (`Item^ item;`, a declarator's
    // name): where a type is only tried (a template argument, a cast's parentheses), `a ^ b` is then
    // no type and is read again as an expression. A parenthesis may not (`a ^ (b)` is exclusive or:
    // no function type returns an owner written `T^(...)`), nor a literal or a unary operator.
    bool caretDeclarator() const
    {
      const Token& next = tok(1);
      if (next.getKind() == TokenKind::Number || next.getKind() == TokenKind::String || next.getKind() == TokenKind::Char)
        return false;
      return !(next.is(P::LParen) || next.is(P::Minus) || next.is(P::Plus) || next.is(P::Bang) || next.is(P::Tilde) ||
               next.is(P::Caret) || next.is(P::PlusPlus) || next.is(P::MinusMinus) || next.is(Kw::sizeof_) || next.is(Kw::new_) ||
               next.is(Kw::true_) || next.is(Kw::false_) || next.is(Kw::nullptr_) || next.is(Kw::this_));
    }

    // Pointer, reference and member-pointer suffixes with their cv-qualifiers. pack, a parameter's: set where a declarator with no
    // name says that it is one (`void (*...)(Ts)`).
    Type* parseTypeSuffixes(Type* type, bool* pack = nullptr)
    {
      for (;;)
      {
        skipAttributes();
        if (at(P::Star))
        {
          PointerType* p = node<PointerType>(pos);
          advance();
          p->pointee = type;
          type = p;
        }
        else if (at(P::Amp))
        {
          LRefType* r = node<LRefType>(pos);
          advance();
          r->referenced = type;
          type = r;
        }
        else if (at(P::AndAnd))
        {
          RRefType* r = node<RRefType>(pos);
          advance();
          r->referenced = type;
          type = r;
        }
        else if (at(P::Caret) && !isC() && caretDeclarator())
        {
          // `T^`: the library's UniquePtr<T> written short, `::UniquePtr<T>` and nothing else (sugar,
          // design.md "T^"; printed back as `T^`, TypeTable.cpp).
          NamedType* owner = node<NamedType>(pos);
          advance();
          NamePart part;
          part.symbol = kwUniquePtr;
          part.hasTemplateArgs = true;
          part.templateArgs = makeSpanOf(std::vector<Node*>{type});
          owner->name.parts = libraryNameParts(part);
          owner->name.global = true;
          type = owner;
        }
        else if (at(Kw::const_) || at(Kw::volatile_))
        {
          ConstType* c = node<ConstType>(pos);
          c->isVolatile = at(Kw::volatile_);
          c->isConst = !c->isVolatile;
          advance();
          c->inner = type;
          type = c;
        }
        else if (atIdent() && spelling() == "__restrict")
          advance();
        // (a macro of specifier words of the C++ the converter reads where a qualifier stands, after the type or its
        // `*`, ParsedFile::specifierMacros: Cycles' `float *ccl_restrict buffer`, Vulkan Memory Allocator's `VmaAllocator
        // VMA_NULLABLE* VMA_NOT_NULL pAllocator`, macros of nothing once clang's nullability qualifiers go; until
        // 2026-12-14 the macro was read as the declarator's name, and the parse lost there; and a function-like macro of
        // nothing with its arguments, its `VMA_LEN_IF_NOT_NULL(allocationCount)` and `VMA_EXTENDS_VK_STRUCT(s)`)
        else if (atSpecifierMacro())
          skipSpecifierMacro();
        else if (at(P::ColonColon) && at(P::Star, 1))
        {
          // T C::* : the qualified name was already consumed into `type`; treat as member pointer.
          advance();
          advance();
          MemberPointerType* m = node<MemberPointerType>(pos);
          m->classType = type;
          m->pointee = nullptr;
          type = m;
        }
        else if (at(P::LParen) && abstractDeclaratorAhead())
        {
          // `T (*)(Args)`, `T (&)[N]`, `T (C::*)(Args)`, `T (**)(Args)`, `T (*(*)(Args))[N]`: the
          // declarator of a type with no name, as a named one's (parseParenthesizedDeclarator).
          Declarator d;
          d.type = type;
          d.ofParameter = pack != nullptr;
          parseParenthesizedDeclarator(d, Scope::Local);
          type = d.type;
          if (pack && d.isPack)
            *pack = true;
        }
        else if (atIdent() && memberPointerAhead())
        {
          // T C::* (abstract) or T C::* name: consume `C::*` here, the name is left to the declarator.
          MemberPointerType* m = node<MemberPointerType>(pos);
          NamedType* cls = node<NamedType>(pos);
          parseQualifiedName(cls->name, true, false);
          advance(); // ::
          advance(); // *
          m->classType = cls;
          m->pointee = type;
          type = m;
        }
        else
          return type;
      }
    }

    // At `(`: is the balanced parameter list followed by `->` (a deduction guide)? A parameter's braced default
    // argument, `std::size_t = {}` (oneTBB's concurrent_unordered_map guides), is in the list.
    bool deductionGuideAhead() const
    {
      int depth = 0, braces = 0;
      for (uint32_t i = pos; i < toks.size(); ++i)
      {
        if (toks[i].getKind() == TokenKind::End || (braces == 0 && toks[i].is(P::Semi)))
          return false;
        if (toks[i].is(P::LBrace))
        {
          if (depth == 0)
            return false;
          ++braces;
        }
        else if (toks[i].is(P::RBrace) && --braces < 0)
          return false;
        else if (toks[i].is(P::LParen))
          ++depth;
        else if (toks[i].is(P::RParen) && --depth == 0)
          return braces == 0 && i + 1 < toks.size() && toks[i + 1].is(P::Arrow);
      }
      return false;
    }

    // Lookahead for `Name::Name::*` without allocating.
    bool memberPointerAhead() const
    {
      // `C::*`, `ns::C::*`, and a class named with template arguments, `Box<T>::*` (each `<...>`
      // skipped, nested ones and `>>` too).
      int i = 0;
      while (atIdent(i))
      {
        ++i;
        if (at(P::Less, i))
        {
          int depth = 0;
          for (;; ++i)
          {
            if (at(TokenKind::End, i) || at(P::Semi, i) || at(P::LBrace, i) || at(P::RBrace, i))
              return false;
            if (at(P::Less, i) || at(P::LParen, i) || at(P::LBracket, i))
              ++depth;
            else if (at(P::Greater, i) || at(P::RParen, i) || at(P::RBracket, i))
              --depth;
            else if (at(P::Shr, i))
              depth -= 2;
            if (depth <= 0)
              break;
          }
          if (depth < 0)
            return false;
          ++i;
        }
        if (!at(P::ColonColon, i))
          return false;
        if (at(P::Star, i + 1))
          return true;
        ++i;
      }
      return false;
    }

    // --- declarations ---

    template<typename T>
    void pushDecl(T* d)
    {
      d->endToken = pos;
      // A C typedef of a SIMD vector (`typedef float __m128 __attribute__((__vector_size__(16)))`,
      // clang's intrinsics headers) is left out: the importer would make it a plain float. So
      // __m128, __m128i, __m128d (their __m256 forms and MMX's __m64) stay the compiler's own vector
      // types, which the code generator's SSE operations work on, and a use of another one (__v4sf) is
      // an unresolved name.
      if (isC() && sawVectorSize)
      {
        sawVectorSize = false;
        if constexpr (std::is_same_v<T, VariableDecl>)
          if (d->flags & DF_Typedef)
            return;
      }
      // A C typedef named _Bool, C's keyword, is not declared (namesCBool).
      if constexpr (std::is_same_v<T, VariableDecl>)
        if ((d->flags & DF_Typedef) && namesCBool(d->name))
          return;
      if constexpr (std::is_same_v<T, VariableDecl>)
      {
        // GCC's target attribute is a function's (finishFunction takes it); GCC and clang ignore it on anything else,
        // with a warning, and C's import does.
        if (std::exchange(pendingGnuTarget, UINT32_MAX) != UINT32_MAX && !isC())
          errorAt(pos, "GCC's target attribute is a function's: the instruction sets its code may use");
        // (returns_twice too: a function pointer's or a variable's is no call's, which GCC and clang ignore, as they do
        // constructor there)
        pendingGnuReturnsTwice = false;
        pendingGnuConstructor = false;
        d->weak = d->weak || pendingGnuWeak;
        // A typedef to which GCC's aligned attribute gives an alignment of its own, its declaration's (`typedef int
        // __attribute__((aligned(16))) a, b;`) or its declarator's (`typedef __int128 __s128 __attribute__((aligned(16)))`,
        // in d->alignment), or MSVC's `__declspec(align(16))` before its type (pendingAlignment: Unreal's `typedef
        // MS_ALIGN(16) T Type GCC_ALIGN(16);` converted for Windows): the type's size with another alignment, which a
        // typedef, an alias in kpp, cannot have. C's import leaves it out, so that a use is an error, never the type without
        // that alignment (until 2026-11-30 it was, and until 2026-12-20 MSVC's was, in kpp code too).
        if ((d->flags & DF_Typedef) && (pendingGnuAlignment || pendingAlignment || d->alignment))
        {
          alignedTypedef();
          return;
        }
        // GCC's mode attribute makes a type of another size (glibc's `typedef int register_t __attribute__ ((__mode__
        // (__word__)));` is 8 bytes, not int's 4): a typedef of it is left out of C's import as an aligned one, anything
        // else is an error (in a C struct its layout's, ClassDecl::importError). Until 2026-11-30 it was skipped. A mode of
        // 8 bytes on an integer type of 8 bytes on every target is its own size, and the typedef its type's: clang's
        // unwind.h `typedef uintptr_t _Unwind_Word __attribute__((__mode__(__unwind_word__)));`, the unwinder's word, the
        // type of what _Unwind_GetIPInfo returns, which libbacktrace's unwind callbacks call (until 2026-12-02 left out:
        // their `pc = _Unwind_GetIPInfo (context, &ip_before_insn);` was "codegen does not support an operator with a
        // class on the right that no function defines yet").
        if (pendingGnuMode && !(isC() && (d->flags & DF_Typedef) && pendingGnuModeEightBytes && eightBytesOnEveryTarget(d->type)))
        {
          if (d->flags & DF_Typedef)
          {
            if (!isC())
              errorAt(pos, "a typedef with GCC's mode attribute (a type of another size) is not supported");
            return;
          }
          errorAt(pos, "GCC's mode attribute (a type of another size) is not supported");
        }
        // `alignas(16) float a[4], b[4];`: every variable of the declaration (it is cleared when the next declaration
        // starts), beside the one GCC's aligned after its name gives (d->alignment).
        if (pendingAlignment && !(d->flags & DF_Typedef))
        {
          if (d->alignment)
            errorAt(pos, "a variable with two alignments, its declaration's and an aligned attribute after its name: write one");
          d->alignment = pendingAlignment;
        }
        // GCC's packed on a data member, its declaration's or its own (`unsigned int ebx __attribute__ ((packed));`,
        // linux/toshiba.h): its alignment 1 (Layout's alignPadding). C ignores it on anything else, as clang does.
        if (pendingGnuPacked)
          d->attributes |= ATTR_Packed;
        if ((d->attributes & ATTR_Packed) && (!currentParent || currentParent->kind != NodeKind::ClassDecl || (d->flags & (DF_Static | DF_Typedef))))
          d->attributes = uint16_t(d->attributes & ~ATTR_Packed);
      }
      scratch.push_back(d);
      // C declares a type before using it: the typedef names seen so far make `(HANDLE)(LONG_PTR)-1`
      // two casts (windows.h's INVALID_HANDLE_VALUE), not a call.
      if (isC())
        if constexpr (std::is_same_v<T, VariableDecl>)
          if ((d->flags & DF_Typedef) && d->name.parts.size() == 1)
            cTypedefNames.insert(d->name.parts[0].symbol);
    }

    // An integer type of 8 bytes on every target kpp builds for: long long, and the C library's typedefs of 64 bits and of a
    // pointer's size (not long, 4 bytes on Windows).
    bool eightBytesOnEveryTarget(const Type* type) const
    {
      if (type && type->kind == NodeKind::BuiltinType)
        return static_cast<const BuiltinType*>(type)->longCount == 2;
      if (!type || type->kind != NodeKind::NamedType || static_cast<const NamedType*>(type)->name.parts.size() != 1)
        return false;
      std::string_view name = symbols.name(static_cast<const NamedType*>(type)->name.parts[0].symbol);
      return name == "intptr_t" || name == "uintptr_t" || name == "int64_t" || name == "uint64_t" || name == "intmax_t" || name == "uintmax_t";
    }

    // A typedef to which GCC's aligned attribute gives an alignment of its own (pushDecl): C's import leaves it out, kpp
    // source cannot write one.
    void alignedTypedef()
    {
      if (!isC())
        errorAt(pos, "a typedef with an aligned attribute of its own: kpp's aliases have their type's alignment (write the alignment on a class)");
    }

    // A C typedef to which GCC's aligned attribute gives an alignment of its own, of the struct its declaration defines
    // (MinGW-w64's setjmp.h: `typedef __attribute__((aligned(16))) struct _SETJMP_FLOAT128 { unsigned long long Part[2]; }
    // SETJMP_FLOAT128;`, an array of which is jmp_buf): a class of the typedef's name derived from the struct, with that
    // alignment, so that the struct's members are its own and its pointer converts to the struct's. The struct keeps C's
    // own alignment (8 there), as `struct _SETJMP_FLOAT128` has it. C's typedef keeps its struct's size, and its alignment
    // may be lower than the struct's: a class that is not C's typedef is an error where its layout is needed
    // (ClassDecl::typedefAlignment). Until 2026-12-05 the import left such a typedef out (alignedTypedef), and MinGW-w64's
    // jmp_buf named a type not declared.
    void alignedTypedefOfItsStruct(NamedType* structType, const Declarator& d, Expr* alignment, uint32_t start)
    {
      ClassDecl* c = decl<ClassDecl>(start);
      c->keyword = Kw::struct_;
      c->name = d.name;
      c->isDefinition = true;
      c->alignment = alignment;
      c->typedefAlignment = true;
      ClassDecl::Base base{structType, Access::Public, false, false};
      c->bases = makeSpanOf(std::vector<ClassDecl::Base>{base});
      pushDecl(c);
      cTypedefNames.insert(d.name.parts[0].symbol); // a type name, as a typedef's
    }

    // C's _Bool keyword as a declared name. A header that typedefs bool after stdbool.h's `#define bool
    // _Bool` (curl's curl_setup.h without HAVE_BOOL_T: `typedef enum { bool_false, bool_true } bool;`)
    // does not compile as C, but the import reads it, and its _Bool would be another type than bool in
    // every declaration of the import (SDL's `const _Bool*`): so nothing of that name is declared.
    bool namesCBool(const QualifiedName& name) const
    {
      return isC() && name.parts.size() == 1 && name.parts[0].symbol == kwCBool;
    }

    // MS C's anonymous member of a named struct type, `MONITORINFO;` in winuser.h's MONITORINFOEXW
    // (its C++ version is `struct tagMONITORINFOEXW : public tagMONITORINFO`), whose members are
    // the enclosing struct's. As the first data member it is what C++ makes it, a base at offset 0:
    // the same layout, and its members found as a base's. Anywhere else a member of a name of its
    // own: the layout stays right, and a use of its members by their names is an error.
    void anonymousMemberOfNamedType(ClassDecl* c, uint32_t start)
    {
      NamedType* type = node<NamedType>(start);
      NamePart part;
      part.symbol = tok().id;
      type->name.parts = makeSpanOf(std::vector<NamePart>{part});
      advance();
      advance(); // ;
      bool first = true;
      for (size_t i = classMembersMark; i < scratch.size() && first; ++i)
      {
        Decl* m = static_cast<Decl*>(scratch[i]);
        if (m->kind == NodeKind::VariableDecl && !(m->flags & (DF_Static | DF_Typedef)))
          first = false;
        else if (m->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(m)->name.empty() && static_cast<ClassDecl*>(m)->isDefinition)
          first = false;
      }
      if (first && c->bases.empty())
      {
        ClassDecl::Base base{};
        base.type = type;
        base.access = Access::Public;
        c->bases = makeSpanOf(std::vector<ClassDecl::Base>{base});
        return;
      }
      VariableDecl* v = decl<VariableDecl>(start);
      v->type = type;
      NamePart name;
      name.symbol = symbols.intern("__anonymous" + std::to_string(start));
      v->name.parts = makeSpanOf(std::vector<NamePart>{name});
      pushDecl(v);
    }

    Decl* lastPushedDecl(size_t mark) const
    {
      return scratch.size() > mark ? static_cast<Decl*>(scratch.back()) : nullptr;
    }

    // The macros of C++ test frameworks before a test's body, and what the body is there: UnitTest++'s, GoogleTest's (a
    // name with `TEST(Suite, Name)`'s two arguments, _F, _P, TYPED_) and Catch2's (its test's name a text).
    struct TestMacro
    {
      enum Body
      {
        Function,    // `void TestBody_Name()`, a function of its own
        Run,         // `void Run()` of the class FixtureNameHelper, derived from the macro's first argument, the fixture
        TestBody,    // `void TestBody()` of the class Fixture_Name_Test, derived so
        TypedTestBody, // of `template<typename TypeParam> class Fixture_Name_Test : public Fixture<TypeParam>`
      };

      std::string_view name;
      Body body;
    };
    static const TestMacro* testMacro(std::string_view name)
    {
      static constexpr TestMacro macros[] = {
        {"TEST", TestMacro::Function},     {"TEST_FIXTURE", TestMacro::Run},    {"TEST_PARAMETRISED_FIXTURE", TestMacro::Run},
        {"GTEST_TEST", TestMacro::Function}, {"TEST_F", TestMacro::TestBody},   {"TEST_P", TestMacro::TestBody},
        {"TYPED_TEST", TestMacro::TypedTestBody}, {"TEST_CASE", TestMacro::Function}, {"TEST_CASE_METHOD", TestMacro::TestBody},
      };
      for (const TestMacro& m : macros)
        if (m.name == name)
          return &m;
      return nullptr;
    }

    // The test at pos, a use of macro and the block after it, as the function that the framework makes of the block, so that
    // the converter's typed rules reach its statements: a fixture's members are found in it, as the class it is a member of
    // derives from the fixture. (The converter writes the test out by its text.) False where no block comes after the use.
    bool parseTest(const TestMacro& macro)
    {
      const uint32_t start = pos;
      advance();
      const uint32_t arguments = pos + 1;
      skipBalanced();
      const Token& last = toks[pos - 2]; // (the test's name, or Catch2's text)
      if (!at(P::LBrace) || (last.getKind() != TokenKind::Identifier && last.getKind() != TokenKind::String))
      {
        restore(start);
        return false;
      }
      const std::string test =
        last.getKind() == TokenKind::Identifier ? std::string(symbols.name(last.id)) : std::to_string(start);
      auto named = [&](const std::string& text)
      {
        NamePart part;
        part.symbol = symbols.intern(text);
        return part;
      };
      auto function = [&](const std::string& name)
      {
        FunctionDecl* f = decl<FunctionDecl>(start);
        BuiltinType* voidType = node<BuiltinType>(start);
        voidType->keyword = Kw::void_;
        f->returnType = voidType;
        f->name.parts = makeSpanOf(std::vector<NamePart>{named(name)});
        f->body = parseBlock();
        f->declaresTypes = true; // (it may: the body's declarations are the class's or the namespace's, not its)
        pushDecl(f);
      };
      // The fixture's type, the macro's first argument.
      NamedType* fixture = nullptr;
      if (macro.body != TestMacro::Function)
      {
        const uint32_t block = pos;
        pos = arguments;
        fixture = node<NamedType>(pos);
        if (!parseQualifiedName(fixture->name, true, false) || !at(P::Comma))
          fixture = nullptr;
        pos = block;
      }
      if (!fixture)
      {
        function("TestBody_" + test);
        return true;
      }
      const std::string fixtureName(symbols.name(fixture->name.last().symbol));
      ClassDecl* c = decl<ClassDecl>(start);
      c->keyword = Kw::class_;
      const NamePart name =
        named(macro.body == TestMacro::Run ? fixtureName + test + "Helper" : fixtureName + "_" + test + "_Test");
      c->name.parts = makeSpanOf(std::vector<NamePart>{name});
      c->isDefinition = true;
      UsingAliasDecl* alias = nullptr;
      if (macro.body == TestMacro::TypedTestBody)
      {
        TemplateParamDecl* parameter = decl<TemplateParamDecl>(start);
        parameter->name = symbols.intern("TypeParam");
        setTemplateParams(c, makeSpanOf(std::vector<Decl*>{parameter}));
        NamedType* argument = node<NamedType>(start);
        argument->name.parts = makeSpanOf(std::vector<NamePart>{named("TypeParam")});
        NamePart& of = fixture->name.parts[fixture->name.parts.size() - 1];
        of.templateArgs = makeSpanOf(std::vector<Node*>{argument});
        of.hasTemplateArgs = true;
        alias = decl<UsingAliasDecl>(start); // `using TestFixture = Fixture<TypeParam>;`, its member
        alias->name = symbols.intern("TestFixture");
        alias->type = fixture;
      }
      c->bases = makeSpanOf(std::vector<ClassDecl::Base>{ClassDecl::Base{fixture, Access::Public, false, false}});
      Decl* savedParent = currentParent;
      Access savedAccess = currentAccess;
      LabelAudience savedAudience = std::exchange(currentAudience, LabelAudience()); // (a label's audience is its class's)
      uint32_t savedClassName = currentClassName;
      currentParent = c;
      currentAccess = Access::Public;
      currentClassName = name.symbol;
      const size_t mark = scratch.size();
      if (alias)
      {
        alias->parent = c;
        pushDecl(alias);
      }
      function(macro.body == TestMacro::Run ? "Run" : "TestBody");
      c->members = makeSpan<Decl*>(mark);
      checkWhenClash(c);
      currentParent = savedParent;
      currentAccess = savedAccess;
      currentAudience = savedAudience;
      currentClassName = savedClassName;
      pushDecl(c);
      return true;
    }

    // Parses one declaration (possibly producing several Decl nodes, e.g. `int a, b;`) and pushes
    // the results onto scratch.
    // Generated members of a kpp enum: `static const int count`, `static const E values[]`,
    // `const char* str() const`, `const char* enumeratorName() const` (the enumerator's name, null for a
    // value that is none: kovarex, 2026-11-11) and `static Optional<E> fromStr(const char* text)` (unless
    // written by hand). Their bodies and initializers come from the compiler (Decl::builtin), not from
    // the AST.
    void addEnumBuiltins(EnumDecl* e, uint32_t start, size_t mark)
    {
      bool hasStr = false, hasFromStr = false, hasEnumeratorName = false, hasUnderlyingType = false;
      for (size_t i = mark; i < scratch.size(); ++i)
      {
        Node* n = scratch[i];
        if (n->kind == NodeKind::UsingAliasDecl && static_cast<UsingAliasDecl*>(n)->name == kwUnderlyingType)
          hasUnderlyingType = true;
        if (n->kind == NodeKind::FunctionDecl)
        {
          auto* f = static_cast<FunctionDecl*>(n);
          if (f->name.parts.size() == 1 && f->name.parts[0].symbol == kwStr)
            hasStr = true;
          if (f->name.parts.size() == 1 && f->name.parts[0].symbol == kwFromStr)
            hasFromStr = true;
          if (f->name.parts.size() == 1 && f->name.parts[0].symbol == kwEnumeratorName)
            hasEnumeratorName = true;
        }
      }
      NamePart part;
      // `using UnderlyingType = u16;`: the enumeration's underlying type, written or int (C++'s
      // std::underlying_type_t<E>, as std::UnderlyingType<E>), for `values[E::UnderlyingType(e)]` (kovarex,
      // 2026-11-16).
      if (!hasUnderlyingType)
      {
        UsingAliasDecl* alias = decl<UsingAliasDecl>(start);
        alias->name = kwUnderlyingType;
        if (e->underlying)
          alias->type = e->underlying;
        else
        {
          BuiltinType* fallback = node<BuiltinType>(start);
          fallback->keyword = Kw::int_;
          alias->type = fallback;
        }
        pushDecl(alias);
      }
      VariableDecl* count = decl<VariableDecl>(start);
      count->flags |= DF_Static | DF_Const;
      count->builtin = BUILTIN_EnumCount;
      BuiltinType* intType = node<BuiltinType>(start);
      intType->keyword = Kw::int_;
      ConstType* constInt = node<ConstType>(start);
      constInt->inner = intType;
      count->type = constInt;
      part.symbol = kwCount;
      count->name.parts = makeSpanOf(std::vector<NamePart>{part});
      pushDecl(count);
      VariableDecl* values = decl<VariableDecl>(start);
      values->flags |= DF_Static | DF_Const;
      values->builtin = BUILTIN_EnumValues;
      // The enum's own name in these types is elaborated, as `enum Round` would be: it finds the enum past an enumerator
      // of its name, which the enum's scope holds (`enum class Round : u8 { Floor, Round }`, the game's: until 2026-12-14
      // fromStr returned a std::Optional<1>, the enumerator's value as the argument, "codegen does not support the type 1").
      NamedType* self = node<NamedType>(start);
      self->name = e->name;
      self->elaborated = true;
      ArrayType* array = node<ArrayType>(start);
      array->element = self;
      array->size = nullptr;
      values->type = array;
      part.symbol = kwValues;
      values->name.parts = makeSpanOf(std::vector<NamePart>{part});
      pushDecl(values);
      if (!hasStr)
      {
        FunctionDecl* str = decl<FunctionDecl>(start);
        str->flags |= DF_Const;
        str->builtin = BUILTIN_EnumStr;
        BuiltinType* ch = node<BuiltinType>(start);
        ch->keyword = Kw::char_;
        ConstType* constChar = node<ConstType>(start);
        constChar->inner = ch;
        PointerType* pointer = node<PointerType>(start);
        pointer->pointee = constChar;
        str->returnType = pointer;
        part.symbol = kwStr;
        str->name.parts = makeSpanOf(std::vector<NamePart>{part});
        pushDecl(str);
      }
      if (!hasEnumeratorName)
      {
        FunctionDecl* name = decl<FunctionDecl>(start);
        name->flags |= DF_Const;
        name->builtin = BUILTIN_EnumEnumeratorName;
        BuiltinType* ch = node<BuiltinType>(start);
        ch->keyword = Kw::char_;
        ConstType* constChar = node<ConstType>(start);
        constChar->inner = ch;
        PointerType* pointer = node<PointerType>(start);
        pointer->pointee = constChar;
        name->returnType = pointer;
        part.symbol = kwEnumeratorName;
        name->name.parts = makeSpanOf(std::vector<NamePart>{part});
        pushDecl(name);
      }
      if (!hasFromStr)
      {
        // `static Optional<E> fromStr(const char* text)`: the code generator lowers it to the
        // library's enumFromStr<E>(text) (design.md 8.4).
        FunctionDecl* from = decl<FunctionDecl>(start);
        from->flags |= DF_Static;
        from->builtin = BUILTIN_EnumFromStr;
        NamedType* selfArg = node<NamedType>(start);
        selfArg->name = e->name;
        selfArg->elaborated = true; // (as values' element)
        NamePart optional;
        optional.symbol = kwOptional;
        optional.hasTemplateArgs = true;
        optional.templateArgs = makeSpanOf(std::vector<Node*>{selfArg});
        NamedType* result = node<NamedType>(start);
        result->name.parts = libraryNameParts(optional);
        result->name.global = true;
        from->returnType = result;
        BuiltinType* ch = node<BuiltinType>(start);
        ch->keyword = Kw::char_;
        ConstType* constChar = node<ConstType>(start);
        constChar->inner = ch;
        PointerType* pointer = node<PointerType>(start);
        pointer->pointee = constChar;
        ParamDecl* text = decl<ParamDecl>(start);
        text->type = pointer;
        text->name = kwText;
        text->parent = from;
        from->params = makeSpanOf(std::vector<Decl*>{text});
        part.symbol = kwFromStr;
        from->name.parts = makeSpanOf(std::vector<NamePart>{part});
        pushDecl(from);
      }
    }

    // `bool isValid() const` (unless written by hand) on a kpp enum and on an `enum class` written in kpp: whether
    // the value is one of the enumerators (kovarex, 2026-11-20: the check after loading one from a deserialiser;
    // `E(raw)` stays the plain conversion). The code generator writes its body (Decl::builtin).
    // Whether the members parsed since mark declare a function of that name (one the enum writes itself replaces the generated).
    // A data member in an enum's body, a kpp enum's or an explicit type's (design.md 33): an error, as the enum's value is
    // its underlying type's and has no room for one (2026-11-23: one was accepted and dropped, silently). A static one is
    // the enum's, as a class's is.
    void enumDataMembersAreErrors(size_t mark)
    {
      for (size_t i = mark; i < scratch.size(); ++i)
        if (scratch[i]->kind == NodeKind::VariableDecl && !(static_cast<Decl*>(scratch[i])->flags & DF_Static))
          errorAt(static_cast<Decl*>(scratch[i])->token, "an enum holds no data member: its value is its underlying type's (a static member is the enum's)");
    }

    bool declaresMember(size_t mark, uint32_t symbol) const
    {
      for (size_t i = mark; i < scratch.size(); ++i)
        if (scratch[i]->kind == NodeKind::FunctionDecl)
        {
          auto* f = static_cast<FunctionDecl*>(scratch[i]);
          if (f->name.parts.size() == 1 && f->name.parts[0].symbol == symbol)
            return true;
        }
      return false;
    }

    void addEnumIsValid(EnumDecl* e, uint32_t start, size_t mark)
    {
      for (size_t i = mark; i < scratch.size(); ++i)
        if (scratch[i]->kind == NodeKind::FunctionDecl)
        {
          auto* f = static_cast<FunctionDecl*>(scratch[i]);
          if (f->name.parts.size() == 1 && f->name.parts[0].symbol == kwIsValid)
            return;
        }
      FunctionDecl* valid = decl<FunctionDecl>(start);
      valid->flags |= DF_Const;
      valid->builtin = BUILTIN_EnumIsValid;
      BuiltinType* boolType = node<BuiltinType>(start);
      boolType->keyword = Kw::bool_;
      valid->returnType = boolType;
      NamePart part;
      part.symbol = kwIsValid;
      valid->name.parts = makeSpanOf(std::vector<NamePart>{part});
      pushDecl(valid);
      (void)e;
    }

    // --- build configuration ---

    // Evaluates a condition made of literals, config constants (`config::name`) and the operators
    // ! && || == != < > <= >= + - on them. An enum-valued config constant compares equal to a
    // qualified name whose last part spells its value: `config::platform == Platform::Windows`.
    // The first config:: constant a condition names that nothing sets and no source declares, as a
    // message (in the file's arena); null when there is none. A when's, an if constexpr's or a requires'
    // condition that is no constant names it so: "config::finalRelease is not declared".
    const char* undeclaredConfig(Expr* e, int depth = 0)
    {
      if (!e || !config || depth > 32)
        return nullptr;
      switch (e->kind)
      {
        case NodeKind::ParenExpr: return undeclaredConfig(static_cast<ParenExpr*>(e)->inner, depth + 1);
        case NodeKind::UnaryExpr: return undeclaredConfig(static_cast<UnaryExpr*>(e)->operand, depth + 1);
        case NodeKind::BinaryExpr:
        {
          auto* b = static_cast<BinaryExpr*>(e);
          const char* m = undeclaredConfig(b->lhs, depth + 1);
          return m ? m : undeclaredConfig(b->rhs, depth + 1);
        }
        case NodeKind::NameExpr:
        {
          auto* n = static_cast<NameExpr*>(e);
          if (n->name.parts.size() < 2 || n->name.parts[0].symbol != kwConfig)
            return nullptr;
          std::string name;
          for (size_t k = 1; k < n->name.parts.size(); ++k)
            name += (k > 1 ? "::" : "") + std::string(symbols.name(n->name.parts[k].symbol));
          if (config->count(name))
            return nullptr;
          std::string text = "config::" + name + " is not declared: nothing sets it (--config " + name +
                             "=VALUE, build.kpp) and no source declares it (`config bool " + name.substr(name.rfind(':') + 1) +
                             " = false;` at a file's top level, design.md \"config:: defaults in source\")";
          char* kept = static_cast<char*>(out.arena.allocate(text.size() + 1, 1));
          memcpy(kept, text.c_str(), text.size() + 1);
          return kept;
        }
        default: return nullptr;
      }
    }

    // The name of the enumerator that e writes beside a config constant (`config::platform == Platform::Windows`), which its spelling
    // alone compares. That it names one the resolver checks (GlobalScope::checkDeclarationConditions). UINT32_MAX for another
    // expression, and in a class template for a name that each instance may give another value: of a template's parameter, with
    // template arguments, a bare one.
    uint32_t spelledEnumerator(const Expr* e) const
    {
      while (e && e->kind == NodeKind::ParenExpr)
        e = static_cast<const ParenExpr*>(e)->inner;
      if (!e || e->kind != NodeKind::NameExpr)
        return UINT32_MAX;
      const QualifiedName& name = static_cast<const NameExpr*>(e)->name;
      if (name.parts.empty() || (name.parts.size() < 2 && inClassTemplate()) || name.typeQualifier || name.parts[0].symbol == kwThisType)
        return UINT32_MAX;
      for (const NamePart& part : name.parts)
        if (part.hasTemplateArgs || part.symbol == UINT32_MAX)
          return UINT32_MAX;
      for (const Decl* p = name.global ? nullptr : currentParent; p; p = p->parent)
        for (const Decl* t : p->templateParams)
          if (t->kind == NodeKind::TemplateParamDecl && static_cast<const TemplateParamDecl*>(t)->name == name.parts[0].symbol)
            return UINT32_MAX;
      return name.last().symbol;
    }

    std::optional<ConfigValue> configValue(Expr* e, int depth = 0)
    {
      if (!e || depth > 32)
        return std::nullopt;
      switch (e->kind)
      {
        case NodeKind::ParenExpr: return configValue(static_cast<ParenExpr*>(e)->inner, depth + 1);
        case NodeKind::LiteralExpr:
        {
          auto* l = static_cast<LiteralExpr*>(e);
          ConfigValue v;
          if (l->literalKind == TokenKind::Keyword)
          {
            v.number = l->keyword == Kw::true_ ? 1 : 0;
            return v;
          }
          if (l->literalKind != TokenKind::Number)
            return std::nullopt;
          const Token& t = toks[l->token];
          // (no floating literal: until 2026-12-26 `config::level < 3.5` compared with 3)
          const std::optional<uint64_t> number = integerLiteralValue(std::string_view(text + t.offset, t.length));
          if (!number || *number > uint64_t(INT64_MAX))
            return std::nullopt;
          v.number = int64_t(*number);
          return v;
        }
        case NodeKind::NameExpr:
        {
          auto* n = static_cast<NameExpr*>(e);
          if (n->name.parts.size() >= 2 && n->name.parts[0].symbol == kwConfig)
          {
            if (!config)
              return std::nullopt;
            // config::NAME, or a library's config::LIB::NAME (--config LIB::NAME=VALUE)
            std::string name;
            for (size_t k = 1; k < n->name.parts.size(); ++k)
              name += (k > 1 ? "::" : "") + std::string(symbols.name(n->name.parts[k].symbol));
            auto it = config->find(name);
            return it == config->end() ? std::nullopt : std::optional<ConfigValue>(it->second);
          }
          return std::nullopt; // (an enumerator is one only beside a config constant: spelledEnumerator)
        }
        case NodeKind::UnaryExpr:
        {
          auto* u = static_cast<UnaryExpr*>(e);
          auto v = configValue(u->operand, depth + 1);
          if (!v || !v->isNumber || u->isKeyword)
            return std::nullopt;
          if (P(u->op) == P::Bang)
            v->number = !v->number;
          else if (P(u->op) == P::Minus)
            v->number = -v->number;
          else
            return std::nullopt;
          return v;
        }
        case NodeKind::BinaryExpr:
        {
          auto* b = static_cast<BinaryExpr*>(e);
          if (b->isKeyword)
            return std::nullopt;
          auto l = configValue(b->lhs, depth + 1), r = configValue(b->rhs, depth + 1);
          ConfigValue v;
          P op = P(b->op);
          if ((l && !l->isNumber) || (r && !r->isNumber))
          {
            // An enumeration's constant beside an enumerator, or two constants.
            const uint32_t named = !l ? spelledEnumerator(b->lhs) : !r ? spelledEnumerator(b->rhs) : UINT32_MAX;
            if ((op != P::EqEq && op != P::NotEq) || ((!l || !r) && named == UINT32_MAX) || (l && r && l->isNumber != r->isNumber))
              return std::nullopt;
            const bool equal = l && r ? l->text == r->text : symbols.name(named) == (l ? l : r)->text;
            v.number = op == P::EqEq ? equal : !equal;
            return v;
          }
          if (!l || !r)
            return std::nullopt;
          switch (op)
          {
            case P::AndAnd: v.number = l->number && r->number; break;
            case P::OrOr: v.number = l->number || r->number; break;
            case P::EqEq: v.number = l->number == r->number; break;
            case P::NotEq: v.number = l->number != r->number; break;
            case P::Less: v.number = l->number < r->number; break;
            case P::Greater: v.number = l->number > r->number; break;
            case P::LessEq: v.number = l->number <= r->number; break;
            case P::GreaterEq: v.number = l->number >= r->number; break;
            case P::Plus: v.number = l->number + r->number; break;
            case P::Minus: v.number = l->number - r->number; break;
            default: return std::nullopt;
          }
          return v;
        }
        default: return std::nullopt;
      }
    }

    // `when (condition) declaration;` (design.md 19): the declaration, which exists only while the
    // constant condition holds; each declaration it makes gets the condition (`when (c) int a, b;`).
    // A local variable's the checker decides (Decl::whenKnown), per instance. At namespace and class
    // scope it is decided here, from config constants and literals, as declaration-scope if
    // constexpr is: true, the declarations are kept (whenKnown 1); false, they are dropped from the
    // program but kept as names a lookup stops at (ClassDecl::absentMembers, ParsedFile::absentDecls),
    // so a misplaced use is an error, never a use of an outer name; a dropped data member's constructor
    // initializers are dropped with it. In a class template, a data member's condition that is not made of
    // these is decided per instance: kept undecided (whenKnown -1), the instance has the member where it
    // holds (GlobalScope::Impl::whenMemberHolds); another declaration's is not supported yet.
    void parseWhen(Scope scope)
    {
      uint32_t start = pos;
      advance();
      expect(P::LParen, "expected '(' after when");
      Expr* cond = parseExpression();
      expect(P::RParen, "expected ')' after the when condition");
      if (inRecovery)
        return;
      if (at(Kw::when_))
      {
        out.diagnostics.push_back({pos, "one when per declaration: join the conditions with &&"});
        inRecovery = true;
        return;
      }
      if (scope == Scope::Enum)
      {
        out.diagnostics.push_back({start, "when declares a variable, a member or a namespace's declaration (design.md 19), not an enumerator"});
        inRecovery = true;
        return;
      }
      std::optional<bool> holds;
      bool perInstance = false; // a class template's member, decided per instance
      if (scope != Scope::Local && !roles) // (format mode reads every declaration)
      {
        std::optional<ConfigValue> value = configValue(cond);
        if (value && value->isNumber)
          holds = value->number != 0;
        else if (scope == Scope::Class && inClassTemplate())
          perInstance = true;
        else
        {
          const char* undeclared = undeclaredConfig(cond);
          out.diagnostics.push_back({cond->token, undeclared ? undeclared
                                                             : "a when at namespace scope or in a class that is no template needs a condition made of config "
                                                               "constants, the enumerators they are compared with and integer literals (design.md 19)"});
          inRecovery = true;
          return;
        }
      }
      size_t mark = scratch.size();
      // (attributes written before the when are the declaration's: `[[noreturn]] when (config::platform == Platform::Windows)
      // static void createMinidumpAndTerminate();`, the merged configurations' form; dropped until 2026-11-11)
      carriedAttributes = pendingAttributes;
      parseDeclarationInner(scope, {});
      if (inRecovery)
        return;
      for (size_t i = mark; i < scratch.size(); ++i)
      {
        Decl* d = static_cast<Decl*>(scratch[i]);
        if (scope == Scope::Local && d->kind != NodeKind::VariableDecl && d->kind != NodeKind::UsingAliasDecl && d->kind != NodeKind::ClassDecl &&
            d->kind != NodeKind::EnumDecl)
        {
          out.diagnostics.push_back({d->token, "when in a block declares a local variable, alias, class or enumeration (design.md 19), not a function or a using"});
          continue;
        }
        if (d->kind == NodeKind::NamespaceDecl || d->kind == NodeKind::ImportDecl)
        {
          out.diagnostics.push_back({d->token, "when declares a declaration, not a namespace or an import (design.md 19)"});
          continue;
        }
        if (perInstance && (d->kind != NodeKind::VariableDecl || (d->flags & (DF_Static | DF_Typedef | DF_Friend))))
        {
          out.diagnostics.push_back({d->token, "a when that each instance of a class template decides (its condition is not made of config constants, the "
                                               "enumerators they are compared with and integer literals) declares a data member (design.md 19): a "
                                               "member function, static member or type is not supported yet"});
          continue;
        }
        d->when = cond;
        if (holds)
          d->whenKnown = *holds ? 1 : 0;
      }
      if (holds)
      {
        const Decl* function = currentParent;
        while (function && function->kind != NodeKind::FunctionDecl)
          function = function->parent;
        if (!function)
          out.declarationConditions.push_back({cond, currentParent, *holds});
      }
      if (holds && !*holds)
      {
        // The declarations do not exist in this configuration; their names stay, for a lookup to stop
        // at (a misplaced use is an error, never a use of an outer name of the same spelling).
        out.droppedWhen = true;
        out.droppedTokens.push_back({start, pos});
        if (scope == Scope::Class && currentParent && currentParent->kind == NodeKind::ClassDecl)
        {
          auto* c = static_cast<ClassDecl*>(currentParent);
          std::vector<Decl*> absent(c->absentMembers.begin(), c->absentMembers.end());
          for (size_t i = mark; i < scratch.size(); ++i)
            absent.push_back(static_cast<Decl*>(scratch[i]));
          c->absentMembers = makeSpanOf(absent);
        }
        else if (scope == Scope::Namespace)
          for (size_t i = mark; i < scratch.size(); ++i)
            out.absentDecls.push_back(static_cast<Decl*>(scratch[i]));
        scratch.resize(mark);
      }
    }

    // Inside a class template's body, or a class's nested in one: a member's `when` may be on its
    // parameters (parseWhen).
    bool inClassTemplate() const
    {
      for (const Decl* p = currentParent; p; p = p->parent)
        if (p->kind == NodeKind::ClassDecl && !p->templateParams.empty())
          return true;
      return false;
    }

    // Two data members of one name that both exist, one of them a `when`'s (design.md 19: several
    // `when`s may declare one name; two existing at once in a configuration are a clash). One decided
    // per class template instance is checked in each instance's layout (codegen's buildStruct).
    void checkWhenClash(ClassDecl* c)
    {
      if (c->absentMembers.empty() && std::none_of(c->members.begin(), c->members.end(), [](const Decl* m) { return m->when != nullptr; }))
        return;
      for (size_t i = 0; i < c->members.size(); ++i)
      {
        auto* a = c->members[i]->kind == NodeKind::VariableDecl ? static_cast<VariableDecl*>(c->members[i]) : nullptr;
        if (!a || a->name.empty())
          continue;
        for (size_t j = i + 1; j < c->members.size(); ++j)
        {
          auto* b = c->members[j]->kind == NodeKind::VariableDecl ? static_cast<VariableDecl*>(c->members[j]) : nullptr;
          if (b && (a->when || b->when) && !(a->when && a->whenKnown < 0) && !(b->when && b->whenKnown < 0) && !b->name.empty() &&
              b->name.last().symbol == a->name.last().symbol)
            out.diagnostics.push_back({b->token, "two when declarations of this member exist at once in this configuration, a clash (design.md 19)"});
        }
      }
    }

    // The line of a token, counted from 1: another declaration's place, in a message.
    uint32_t lineOf(uint32_t token) const
    {
      return token < toks.size() ? uint32_t(std::count(text, text + toks[token].offset, '\n')) + 1 : 0;
    }

    // The token of a declaration's name, the first that spells it from the declaration's first token (`f64 x = 2.5;`: x),
    // where an error about the name points.
    uint32_t nameTokenOf(const Decl* d, uint32_t symbol) const
    {
      for (uint32_t t = d->token; t < toks.size() && t < d->endToken; ++t)
        if (toks[t].getKind() == TokenKind::Identifier && toks[t].id == symbol)
          return t;
      return d->token;
    }

    // Two declarations of one name among a class's members, which C++ refuses ([class.mem] 5, [basic.scope.scope] 4): two
    // data members, static or not, a data member beside a member function or an enumerator of an unscoped enumeration the
    // class declares, two aliases of the name (of one type too, as clang and GCC have it in a class) or an alias beside a
    // data member or a function, and two definitions of a nested class or enumeration. Functions of one name are overloads,
    // a nested class or enumeration beside a data member or a function is hidden by it, as in C++ (classes/nested_class_and_
    // member_function_of_one_name), an alias beside a class of its name may name it (`typedef struct Node {...} Node;`), and
    // `when` declarations are checkWhenClash's. Not the names the parser writes itself (`__alt_`, `__Alt_`: a typed union's
    // alternative named twice is checkEnumeratorsDeclaredOnce's). Until 2026-12-15 kpp source had them: both data members
    // were laid out and the name read the first, an alias's name the first alias, and beside an enumerator a member access
    // read the enumerator, silently.
    void checkMembersDeclaredOnce(ClassDecl* c)
    {
      if (!isKpp() || roles)
        return;
      struct Named
      {
        uint32_t symbol;
        const Decl* decl;
        char kind; // 'v' a data member or an enumerator, 'f' a member function, 'a' an alias, 't' a nested class's or enumeration's definition
      };
      std::vector<Named> named;
      auto add = [&](uint32_t symbol, const Decl* d, char kind)
      {
        if (symbol != UINT32_MAX && !symbols.name(symbol).starts_with("__"))
          named.push_back({symbol, d, kind});
      };
      for (const Decl* m : c->members)
      {
        if (m->when || (m->flags & DF_Friend))
          continue;
        if (m->kind == NodeKind::VariableDecl)
        {
          // (not a specialization of a static data member template, which declares no name of its own)
          const QualifiedName& name = static_cast<const VariableDecl*>(m)->name;
          if (name.parts.size() == 1 && !name.parts[0].hasTemplateArgs)
            add(name.parts[0].symbol, m, (m->flags & DF_Typedef) ? 'a' : 'v');
        }
        else if (m->kind == NodeKind::UsingAliasDecl && !(m->flags & DF_Implicit))
          add(static_cast<const UsingAliasDecl*>(m)->name, m, 'a');
        else if (m->kind == NodeKind::FunctionDecl && !(m->flags & (DF_Constructor | DF_Destructor)))
        {
          const QualifiedName& name = static_cast<const FunctionDecl*>(m)->name;
          if (name.parts.size() == 1 && name.parts[0].special == 0)
            add(name.parts[0].symbol, m, 'f');
        }
        else if (m->kind == NodeKind::ClassDecl && static_cast<const ClassDecl*>(m)->isDefinition)
        {
          const QualifiedName& name = static_cast<const ClassDecl*>(m)->name;
          if (name.parts.size() == 1 && !name.parts[0].hasTemplateArgs)
            add(name.parts[0].symbol, m, 't');
        }
        else if (m->kind == NodeKind::EnumDecl && static_cast<const EnumDecl*>(m)->isDefinition)
        {
          auto* e = static_cast<const EnumDecl*>(m);
          if (e->name.parts.size() == 1)
            add(e->name.parts[0].symbol, m, 't');
          if (!e->isClass)
            for (const Decl* en : e->enumerators)
              if (en->kind == NodeKind::EnumeratorDecl)
                add(static_cast<const EnumeratorDecl*>(en)->name, en, 'v');
        }
      }
      if (named.size() < 2)
        return;
      std::stable_sort(named.begin(), named.end(), [](const Named& a, const Named& b) { return a.symbol < b.symbol; });
      std::string owner =
        c->name.empty() || c->name.last().symbol == UINT32_MAX ? std::string("this class") : std::string(symbols.name(c->name.last().symbol));
      for (size_t g = 0, end = 0; g < named.size(); g = end)
      {
        end = g + 1;
        while (end < named.size() && named[end].symbol == named[g].symbol)
          ++end;
        const Named* variable = nullptr; // the first data member or enumerator of the name
        const Named* function = nullptr; // its first member function
        const Named* alias = nullptr;    // its first alias
        const Named* type = nullptr;     // its first nested class or enumeration
        auto earliest = [](std::initializer_list<const Named*> list)
        {
          const Named* first = nullptr;
          for (const Named* n : list)
            if (n && (!first || n->decl->token < first->decl->token))
              first = n;
          return first;
        };
        for (size_t k = g; k < end; ++k)
        {
          const Named& n = named[k];
          const Named* first = n.kind == 't' ? type : n.kind == 'f' ? earliest({variable, alias}) : earliest({variable, function, alias});
          if (first)
            errorAt(nameTokenOf(n.decl, n.symbol), keptMessage(std::string(symbols.name(n.symbol)) + " is declared twice in " + owner +
                                                                " (first at line " + std::to_string(lineOf(first->decl->token)) + ")"));
          const Named*& firstOfKind = n.kind == 'v' ? variable : n.kind == 'f' ? function : n.kind == 'a' ? alias : type;
          if (!firstOfKind)
            firstOfKind = &n;
        }
      }
    }

    // An enumerator named twice in a scoped enumeration, or an alternative in one typed union, which C++ refuses ([basic.
    // scope.scope] 4). Until 2026-12-15 an enum class had both: its count and values counted the second, and its name was
    // the first's value, silently. (An unscoped enumeration's enumerators are names of its scope, checked with the others:
    // checkMembersDeclaredOnce in a class, the program's top-level names in a namespace, the walk's locals in a block.)
    void checkEnumeratorsDeclaredOnce(const std::vector<Decl*>& enumerators, std::string_view owner)
    {
      if (!isKpp() || roles || enumerators.size() < 2)
        return;
      std::vector<std::pair<uint32_t, const Decl*>> named; // (name, enumerator), in their order
      for (const Decl* en : enumerators)
        if (en->kind == NodeKind::EnumeratorDecl && static_cast<const EnumeratorDecl*>(en)->name != UINT32_MAX)
          named.push_back({static_cast<const EnumeratorDecl*>(en)->name, en});
      std::stable_sort(named.begin(), named.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
      for (size_t k = 1, first = 0; k < named.size(); ++k)
      {
        if (named[k].first != named[k - 1].first)
        {
          first = k;
          continue;
        }
        errorAt(named[k].second->token, keptMessage(std::string(symbols.name(named[k].first)) + " is declared twice in " + std::string(owner) +
                                                      " (first at line " + std::to_string(lineOf(named[first].second->token)) + ")"));
      }
    }

    // `if constexpr (condition) { declarations } else { declarations }` at namespace or class
    // scope. The condition is evaluated here, from config constants and literals, and only the
    // declarations of the taken branch are kept; the others are skipped without being parsed.
    void parseStaticIf(Scope scope, bool alreadyTaken)
    {
      advance();
      advance();
      expect(P::LParen, "expected '(' after if constexpr");
      Expr* cond = parseExpression();
      expect(P::RParen, "expected ')'");
      std::optional<ConfigValue> value = configValue(cond);
      if (!roles && (!value || !value->isNumber)) // (format mode reads every branch)
      {
        const char* undeclared = undeclaredConfig(cond);
        if (!inRecovery) // (what is wrong in the condition itself is said)
          out.diagnostics.push_back({cond->token, undeclared ? undeclared // (at the name, as a when's)
                                                             : "an if constexpr around declarations needs a condition made of config constants, the "
                                                               "enumerators they are compared with and integer literals (design.md 19)"});
      }
      else if (!roles)
        out.declarationConditions.push_back({cond, currentParent, value->number != 0});
      bool take = !alreadyTaken && value && value->isNumber && value->number != 0;
      parseStaticIfBranch(scope, take || roles);
      if (accept(Kw::else_))
      {
        if (at(Kw::if_) && at(Kw::constexpr_, 1))
          parseStaticIf(scope, alreadyTaken || take);
        else
          parseStaticIfBranch(scope, (!alreadyTaken && !take) || roles);
      }
    }

    void parseStaticIfBranch(Scope scope, bool keep)
    {
      if (!at(P::LBrace))
      {
        error("expected '{' after the if constexpr condition");
        return;
      }
      if (!keep)
      {
        uint32_t from = pos;
        skipBalanced();
        out.droppedTokens.push_back({from, pos});
        return;
      }
      advance();
      while (!at(P::RBrace) && !at(TokenKind::End))
        parseDeclaration(scope);
      expect(P::RBrace, "expected '}' closing if constexpr");
    }

    // A declaration at namespace scope is not static (kovarex, 2026-12-05: "We have private for file only stuff"): a
    // file's own names are private (design.md 15), at its top level and in a namespace's block, a suite's are its own
    // (8.7), C's are the program's.
    // kpp took C++'s `static` there as a global name, silently (OpenTTD's static operators, converted with it, were
    // candidates for every file's operators). The declarations parsed from `start` (scratch from `mark`); the error is
    // at the word, the first `static` of the declaration's tokens outside its parentheses, brackets and braces (its
    // specifiers, after a template header, attributes or a `when`'s condition), whose token goes to
    // ParsedFile::topLevelStatics: the converter's last pass drops those its conversion left (withTopLevelStaticsDropped).
    // Once per declaration: those of an if constexpr's or extern "C"'s block were their own parseDeclaration's, which
    // checked them (staticsChecked) before the block's.
    void checkNamespaceStatic(Scope scope, size_t mark, uint32_t start)
    {
      if (!isKpp() || scope != Scope::Namespace || inRecovery)
        return;
      Decl* d = nullptr;
      for (size_t i = mark; i < scratch.size(); ++i)
        if (Decl* each = static_cast<Decl*>(scratch[i]);
            (each->flags & DF_Static) && !(each->flags & DF_Friend) && staticsChecked.insert(each).second && !d)
          d = each;
      if (!d)
        return;
      uint32_t keyword = start;
      for (int depth = 0; keyword < pos && !(depth == 0 && toks[keyword].is(Kw::static_)); ++keyword)
        if (toks[keyword].is(P::LParen) || toks[keyword].is(P::LBracket) || toks[keyword].is(P::LBrace))
          ++depth;
        else if (toks[keyword].is(P::RParen) || toks[keyword].is(P::RBracket) || toks[keyword].is(P::RBrace))
          --depth;
      if (keyword < pos)
        out.topLevelStatics.push_back(keyword);
      else
        keyword = d->token; // (no word of its own: said at the declaration)
      out.diagnostics.push_back({keyword, (d->flags & DF_ExternC) ? "a declaration of C linkage is not static: C's names are the program's "
                                                                    "(write nothing, or private outside extern \"C\" for a name of its file)"
                                          : inSuite && currentParent == suiteParent
                                            ? "a suite's declaration is not static: its names are its own already, seen by its tests "
                                              "(design.md 8.7), write nothing"
                                          : currentParent && currentParent->kind == NodeKind::NamespaceDecl &&
                                              static_cast<NamespaceDecl*>(currentParent)->name == UINT32_MAX
                                            ? "an unnamed namespace's declaration is not static: its names are the namespace's around it, write "
                                              "nothing (or private outside the unnamed namespace for a name of its file, design.md 15)"
                                          : currentParent ? "a namespace's declaration is not static: write private for a name of its file "
                                                            "(design.md 15), or nothing for a global one"
                                                          : "a top-level declaration is not static: write private for a name of its file "
                                                            "(design.md 15), or nothing for a global one"});
    }

    // What a declaration marked private declares instead of a name of its file, for the error (design.md 15: an audience
    // stands on a declaration that declares a name), or null where it declares one. Until 2026-12-20 each was taken: a
    // private explicit specialization of a function template and a private deduction guide reached every file, silently,
    // and the rest meant nothing (a private partial specialization of a variable template hid the template in its file).
    const char* privateDeclaresNoName(const Decl* d)
    {
      const char* specialization = "private is for a declaration that declares a name, and a specialization declares none: it is "
                                   "its template's, seen wherever the template is (design.md 15)";
      const char* outOfItsBlock = "private is for a declaration that declares a name, and a definition out of its class's or "
                                  "namespace's block declares none: it is what its declaration there says (design.md 15)";
      switch (d->kind)
      {
        case NodeKind::DeductionGuideDecl:
          return "private is for a declaration that declares a name, and a deduction guide declares none: it guides its class "
                 "template wherever the template is named (design.md 15)";
        case NodeKind::StaticAssertDecl:
          return "private is for a declaration that declares a name, and a static_assert declares none (design.md 15)";
        case NodeKind::ExplicitInstantiationDecl:
          return "private is for a declaration that declares a name, and an explicit instantiation declares none (design.md 15)";
        case NodeKind::FunctionDecl:
        {
          auto* f = static_cast<const FunctionDecl*>(d);
          if ((f->flags & DF_Specialization) || (!f->name.empty() && f->name.last().hasTemplateArgs))
            return specialization;
          if (f->name.parts.size() > 1)
            return outOfItsBlock;
          if (!currentParent && f->name.parts.size() == 1 && f->name.parts[0].symbol == kwMain && !f->name.global)
            return "private is for a declaration that declares a name, and main declares none of its file: it is where the "
                   "program starts (design.md 15)";
          return nullptr;
        }
        case NodeKind::ClassDecl:
        {
          auto* c = static_cast<const ClassDecl*>(d);
          if (c->flags & DF_Specialization)
            return specialization;
          return c->name.parts.size() > 1 ? outOfItsBlock : nullptr;
        }
        case NodeKind::VariableDecl:
        {
          auto* v = static_cast<const VariableDecl*>(d);
          if ((v->flags & DF_Specialization) || (!v->name.empty() && v->name.last().hasTemplateArgs))
            return specialization;
          return v->name.parts.size() > 1 ? outOfItsBlock : nullptr;
        }
        default: return nullptr;
      }
    }

    // `enum class Mode { Idle, private Broken }`: an enumerator is its enumeration's, with no audience of its own (design.md
    // 15). Said, and the enumerator read; until 2026-12-20 "expected declaration (at 'private')".
    void skipPrivateEnumerator()
    {
      if (!at(Kw::private_) || !atIdent(1))
        return;
      out.diagnostics.push_back({pos, "an enumerator is not private: it is its enumeration's, seen wherever the enumeration is "
                                      "(a file's own enumeration is private as a whole, design.md 15)"});
      advance();
    }

    // The audiences `private(AUDIENCE)` names (design.md 15): who may name what the declaration declares.
    enum class Audience : uint8_t
    {
      File,
      Class,
      Package,
      Library,
      Namespace,
      List, // functions and classes, `private(Inserter::update, Belt)`
      Bad,  // (said where it was read)
    };

    // With the `(` of an audience `ahead`: how far past its `)` the next token is, or 0 when no `)` comes before the
    // declaration's `;` or a brace.
    int audienceEnd(int ahead) const
    {
      int depth = 0;
      for (int i = ahead;; ++i)
      {
        if (at(P::LParen, i))
          ++depth;
        else if (at(P::RParen, i) && --depth == 0)
          return i + 1;
        else if (at(P::Semi, i) || at(P::LBrace, i) || at(P::RBrace, i) || at(TokenKind::End, i))
          return 0;
      }
    }

    // The names of an audience's list of functions and classes, `private(Inserter::update, Belt)`, at its `(`, whose `)` is
    // end - 1 tokens ahead: read through it into the file's lists (ParsedFile::audienceLists), and the list's number there. 0
    // where one is no function's or class's name, which is said here.
    uint16_t readAudienceList(int end)
    {
      const uint32_t close = pos + uint32_t(end) - 1;
      ParsedFile::AudienceList list;
      list.in = currentParent;
      std::set<std::string> keys;
      std::vector<std::string> shown;
      const char* wrong = nullptr;
      uint32_t wrongAt = pos;
      while (pos < close && !wrong)
      {
        advance(); // (the `(` or a `,`)
        const uint32_t from = wrongAt = pos;
        ParsedFile::AudienceList::Name n;
        n.token = pos;
        if (!parseQualifiedName(n.name, false) || pos > close)
        {
          wrong = "private's audience is a list of functions and classes, `private(Inserter::update, Belt)`: expected the name of one "
                  "(design.md 15)";
          break;
        }
        std::string text;
        for (uint32_t k = from; k < pos; ++k)
        {
          std::string_view word = spelling(toks[k]);
          bool wordy = toks[k].getKind() == TokenKind::Identifier || toks[k].getKind() == TokenKind::Keyword;
          if (wordy && k > from && (toks[k - 1].getKind() == TokenKind::Identifier || toks[k - 1].getKind() == TokenKind::Keyword))
            text += ' '; // (`operator new`)
          text += word;
        }
        bool arguments = false, conversion = false;
        for (const NamePart& part : n.name.parts)
        {
          arguments = arguments || part.hasTemplateArgs;
          conversion = conversion || part.special == 3;
        }
        if (arguments)
          wrong = "a list of functions and classes as private's audience names a template without arguments: every instance of it is "
                  "the audience (design.md 15)";
        else if (conversion)
          wrong = "a list of functions and classes as private's audience names no conversion function: name its class (design.md 15)";
        else if (!at(P::Comma) && pos != close)
        {
          wrongAt = pos;
          wrong = "expected ',' or ')' after a name in private's list of functions and classes (design.md 15)";
        }
        if (keys.insert(text).second)
          shown.push_back(text);
        n.text = std::move(text);
        list.names.push_back(std::move(n));
      }
      if (!wrong && list.names.empty())
        wrong = "private's audience is a list of functions and classes, `private(Inserter::update, Belt)`: expected the name of one "
                "(design.md 15)";
      while (pos <= close)
        advance();
      if (wrong)
      {
        out.diagnostics.push_back({wrongAt, wrong});
        return 0;
      }
      for (size_t i = 0; i < shown.size(); ++i)
        list.shown += (i == 0 ? "" : i + 1 == shown.size() ? " and " : ", ") + shown[i];
      for (const std::string& key : keys)
        list.key += (list.key.empty() ? "" : ", ") + key;
      // (read again, after the parser went back to before it)
      for (size_t i = out.audienceLists.size(); i-- > 0 && out.audienceLists[i].names[0].token >= list.names[0].token;)
        if (out.audienceLists[i].names[0].token == list.names[0].token)
        {
          out.audienceLists[i] = std::move(list);
          return uint16_t(i + 1);
        }
      if (out.audienceLists.size() >= UINT16_MAX)
      {
        out.diagnostics.push_back({close, "a file has at most 65535 lists of functions and classes as audiences (design.md 15)"});
        return 0;
      }
      out.audienceLists.push_back(std::move(list));
      return uint16_t(out.audienceLists.size());
    }

    // `private(AUDIENCE)`, at its `(`: the audience read, through its `)`, a list's number in list (readAudienceList). What
    // names no audience is said here, and read as Bad.
    Audience readAudience(uint16_t& list)
    {
      uint32_t open = pos;
      int end = audienceEnd(0);
      if (!end)
      {
        out.diagnostics.push_back({open, "expected ')' after private's audience"});
        advance();
        return Audience::Bad;
      }
      auto audienceWord = [&](int i)
      {
        return atIdent(kwFile, i) || atIdent(kwPackage, i) || atIdent(kwLibrary, i) || at(Kw::class_, i) || at(Kw::namespace_, i);
      };
      Audience audience = Audience::Bad;
      if (end == 3 && atIdent(kwFile, 1))
        audience = Audience::File;
      else if (end == 3 && at(Kw::class_, 1))
        audience = Audience::Class;
      else if (end == 3 && atIdent(kwPackage, 1))
        audience = Audience::Package;
      else if (end == 3 && atIdent(kwLibrary, 1))
        audience = Audience::Library;
      else if (end == 3 && at(Kw::namespace_, 1))
        audience = Audience::Namespace;
      else if (atIdent(1) || at(P::ColonColon, 1) || audienceWord(1))
      {
        // (names, `private(Inserter::update, Belt)`: an audience's word among them is a second audience)
        audience = Audience::List;
        for (int i = 1; i < end - 1; ++i)
          if ((at(P::LParen, i - 1) || at(P::Comma, i - 1)) && (at(P::Comma, i + 1) || at(P::RParen, i + 1)) && audienceWord(i))
          {
            out.diagnostics.push_back({open + uint32_t(i), "a declaration has one audience: private(file), private(package), "
                                                           "private(library), private(namespace) or a list of functions and "
                                                           "classes, not several (design.md 15)"});
            audience = Audience::Bad;
            break;
          }
      }
      else
        out.diagnostics.push_back({open + 1, "private's audience is file, package, library, namespace, class (on a class's label) or "
                                             "a list of functions and classes (design.md 15)"});
      if (audience == Audience::List)
      {
        list = readAudienceList(end);
        return list ? Audience::List : Audience::Bad;
      }
      for (int i = 0; i < end; ++i)
        advance();
      return audience;
    }

    // `private` without a colon before a class's member, friend or local (design.md 15's private is a file's): said, and the
    // declaration read. Until 2026-12-20 "expected declaration (at 'private')", and the member lost.
    void skipMisplacedPrivate(Scope scope)
    {
      if (!isKpp() || !at(Kw::private_))
        return;
      // (`private(file) i32 count;` in a class or a function too, its audience passed over with it)
      int after = at(P::LParen, 1) ? audienceEnd(1) : 1;
      if (!after || at(P::Colon, after))
        return;
      if (scope != Scope::Class && scope != Scope::Local)
        return;
      if (scope == Scope::Class)
        out.diagnostics.push_back({pos, at(Kw::friend_, 1)
                                          ? "a friend is not private: a friend declaration names what sees the class's private "
                                            "members, and is no member itself"
                                          : "a class's member is private under the label `private:`, not by the word before it "
                                            "(that private is a file's, design.md 15)"});
      else
        out.diagnostics.push_back({pos, "a local is not private: it is its block's already (private is a file's, design.md 15)"});
      for (int i = 0; i < after; ++i)
        advance();
    }

    void parseDeclaration(Scope scope)
    {
      DepthGuard guard(*this);
      if (depth > 400)
      {
        error("nesting too deep");
        recover();
        return;
      }
      size_t mark = scratch.size();
      uint32_t start = pos;
      if ((numberedLocals || !numberedNames.empty()) && scope != Scope::Local && !insideFunction())
      {
        numberedLocals = 0; // (each function at file or class level numbers its own)
        numberedNames.clear();
      }
      if (pendingPackAt != UINT32_MAX)
        errorAt(std::exchange(pendingPackAt, UINT32_MAX), "[[packed(N)]] lays out a class: write it after `struct`, `class` or `union`");
      if (!std::exchange(attributesBeforeTest, false))
      {
        pendingAlignment = nullptr; // an alignas belongs to the declaration it is written in, never the next one
        pendingPack = 0;
        pendingGnuPacked = false;
        pendingGnuAlignment = nullptr;
        pendingGnuMode = false;
        pendingGnuTarget = UINT32_MAX;
        pendingGnuReturnsTwice = false;
        pendingGnuConstructor = false;
        pendingGnuWeak = false;
      }
      // `private int helper();` at file scope: the declaration's names are its file's own (design.md 15).
      bool filePrivate = false;
      // `private(package) i32 helper();`, `private(library) ...`, `private(Inserter::update, Belt) ...`: its package's, its
      // library's, a list's of functions and classes, with its number (design.md 15), AUDIENCE_*.
      uint8_t audience = AUDIENCE_Program;
      uint16_t audienceList = 0;
      uint32_t privateToken = pos;
      // (after attributes too, in C++'s order of them and `static`, `[[noreturn]] private void fail()`: they are the
      // declaration's, carried to it as a template header carries those after it; SDL3's converted `#ifdef __clang__
      // __attribute__((noinline)) #endif static void get_scaler_datas(...)`, whose #endif kept the attribute from the
      // `private` written for its `static`)
      if (int after = scope == Scope::Namespace && isKpp() ? attributesAhead() : 0;
          after && at(Kw::private_, after) && !at(P::Colon, after + 1))
      {
        pendingAttributes = 0;
        skipAttributes();
        carriedAttributes |= pendingAttributes;
      }
      skipMisplacedPrivate(scope);
      if (scope == Scope::Namespace && at(Kw::private_) && !at(P::Colon, 1))
      {
        // (in a named namespace's block too: a name of the namespace its file alone sees; a suite's names are its own
        // already, an unnamed namespace's its parent's)
        bool namedNamespace = currentParent && currentParent->kind == NodeKind::NamespaceDecl &&
                              static_cast<NamespaceDecl*>(currentParent)->name != UINT32_MAX && !(inSuite && currentParent == suiteParent);
        if ((currentParent && !namedNamespace) || isC())
          out.diagnostics.push_back({pos, "private is for the declarations of a file's top level and of its named namespaces' blocks"});
        filePrivate = (!currentParent || namedNamespace) && !isC();
        privateToken = pos;
        advance();
        // `private(file)` is bare `private`; the namespace's audience is planned (design.md 15): said, and read as the file's
        if (isKpp() && at(P::LParen))
        {
          const char* planned = nullptr;
          switch (readAudience(audienceList))
          {
            case Audience::File:
            case Audience::Bad:
              break;
            case Audience::Class:
              planned = "private(class) is a class's label, `private(class):`: a namespace's declaration is private or "
                        "private(file) for a name of its file (design.md 15)";
              break;
            case Audience::Package:
              audience = filePrivate ? AUDIENCE_Package : AUDIENCE_Program;
              break;
            case Audience::Library:
              audience = filePrivate ? AUDIENCE_Library : AUDIENCE_Program;
              break;
            case Audience::Namespace:
              planned = namedNamespace ? "private(namespace) is not built yet: write private for a name of its file, or nothing "
                                         "for the program's (design.md 15)"
                                       : "private(namespace) stands in a named namespace's block: the global namespace is the "
                                         "program's (design.md 15)";
              break;
            case Audience::List:
              audience = filePrivate ? AUDIENCE_List : AUDIENCE_Program;
              break;
          }
          if (planned)
            out.diagnostics.push_back({privateToken, planned});
          if (audience)
            filePrivate = false;
        }
        // (a test and a suite declare no name either, and are read before the declarations below; until 2026-12-20 `private
        // test` and `private suite` were taken, and meant nothing)
        bool test = atIdent(kwTest) && (at(TokenKind::String, 1) || (atIdent(1) && (at(P::LBrace, 2) || at(P::Colon, 2))));
        bool suite = atIdent(kwTestSuite) && atIdent(1) && (at(P::LBrace, 2) || atIdent(kwDepends, 2) || atIdent(kwTags, 2));
        if ((filePrivate || audience) && isKpp() && test)
          out.diagnostics.push_back({privateToken, "private is for a declaration that declares a name, and a test declares none (design.md 15)"});
        else if ((filePrivate || audience) && isKpp() && suite)
          out.diagnostics.push_back({privateToken, "private is for a declaration that declares a name, and a suite declares none: its "
                                                   "names are its own already, seen by its tests (design.md 15)"});
      }
      // `config TYPE NAME = DEFAULT;` (design.md, "config:: defaults in source") is read before parsing
      // and its tokens dropped (dropConfigDeclarations) where it may stand: first on its line at the
      // file's top level. One the parser meets stands elsewhere.
      if (isKpp() && tok().getKind() == TokenKind::Identifier && tok().id == kwConfig &&
          (at(TokenKind::Identifier, 1) || at(TokenKind::Keyword, 1)))
      {
        error("a config declaration (config TYPE NAME = DEFAULT;) stands at a file's top level, first on its line");
        recover();
        return;
      }
      // `flags NAME : STORAGE { ... }` (design.md 27): the class it stands for, read as written.
      if (isKpp() && scope != Scope::Local && atIdent(kwFlags) && atIdent(1) && (at(P::Colon, 2) || at(P::LBrace, 2)) && !spliceFlags())
      {
        recover();
        return;
      }
      parseDeclarationInner(scope, {});
      if ((filePrivate || audience) && !inRecovery)
        for (size_t i = mark; i < scratch.size(); ++i)
        {
          Decl* d = static_cast<Decl*>(scratch[i]);
          bool isOperator = d->kind == NodeKind::FunctionDecl && !static_cast<FunctionDecl*>(d)->name.empty() &&
                            static_cast<FunctionDecl*>(d)->name.last().special == 2;
          if (d->kind == NodeKind::NamespaceDecl || d->kind == NodeKind::ImportDecl || (d->flags & DF_ExternC))
            out.diagnostics.push_back({d->token, audience == AUDIENCE_Package   ? "a private(package) declaration declares a name of its package: no namespace, import or extern \"C\""
                                                 : audience == AUDIENCE_Library ? "a private(library) declaration declares a name of its library: no namespace, import or extern \"C\""
                                                 : audience == AUDIENCE_List    ? "a declaration private to a list of functions and classes declares a name for them: no namespace, import or extern \"C\""
                                                                                : "a private declaration declares a name of its file: no namespace, import or extern \"C\""});
          else if (const char* none = privateDeclaresNoName(d))
          {
            out.diagnostics.push_back({privateToken, none});
            continue; // (read as written without it: no other error follows from it)
          }
          // (a package's, a library's or a list's operator would need the rules a file's private operator has, at every
          // audience: not built yet, design.md 15; nor a using-directive with an audience beside its file's)
          else if (audience && isOperator)
          {
            out.diagnostics.push_back({privateToken, audience == AUDIENCE_List
                                                       ? "an operator of a list of functions and classes is not built yet: write private for an "
                                                         "operator of its file, or nothing for the program's (design.md 15)"
                                                       : "an operator of a package or a library is not built yet: write private for an operator "
                                                         "of its file, or nothing for the program's (design.md 15)"});
            continue;
          }
          else if (audience && d->kind == NodeKind::UsingDirectiveDecl)
          {
            out.diagnostics.push_back({privateToken, audience == AUDIENCE_List
                                                       ? "a using-directive of a list of functions and classes is not built yet: write private "
                                                         "for one of its file, or nothing for the program's (design.md 15)"
                                                       : "a using-directive of a package or a library is not built yet: write private for one "
                                                         "of its file, or nothing for the program's (design.md 15)"});
            continue;
          }
          if (audience)
          {
            d->audience = audience;
            d->audienceList = audienceList;
            continue;
          }
          // (an operator's candidates are the operands' namespaces' and the file's top-level private ones: one private in a
          // namespace would be no candidate, or another's that is no candidate in C++)
          else if (currentParent && d->kind == NodeKind::FunctionDecl && !static_cast<FunctionDecl*>(d)->name.empty() &&
                   static_cast<FunctionDecl*>(d)->name.last().special == 2)
            out.diagnostics.push_back({d->token, "a private operator is a file's top-level declaration, not a namespace's: write it at the "
                                                 "top level, or without private"});
          d->filePrivate = true;
        }
      checkNamespaceStatic(scope, mark, start);
      if (inRecovery)
      {
        scratch.resize(mark);
        if (pos == start)
          advance();
        recover();
        ErrorDecl* e = decl<ErrorDecl>(start);
        e->endToken = pos;
        pushDecl(e);
      }
    }

    struct TemplateHeader
    {
      Span<Decl*> params;
      bool present = false;
      Expr* requiresClause = nullptr;
      bool nested = false; // after another header: a member template's own (`template<class T> template<class U> void Box<T>::f(U)`)
    };

    // `members(T)[i].type` (or ownMembers(T)'s, alternatives(U)'s) where a type is written: the type of T's i-th member
    // (design.md 8.3).
    bool atIndexedDescriptorType()
    {
      if (!(atIdent(kwMembers) || atIdent(kwOwnMembers) || atIdent(kwAlternatives)) || !at(P::LParen, 1))
        return false;
      int close = balancedClose(1);
      if (close < 0 || !at(P::LBracket, close + 1))
        return false;
      int indexClose = balancedClose(close + 1);
      return indexClose >= 0 && at(P::Dot, indexClose + 1) && atIdent(kwTypeMember, indexClose + 2);
    }

    // The token closing the bracket group that opens `ahead` tokens on, as an offset from here; -1 at the end.
    int balancedClose(int ahead) const
    {
      P open = P(tok(ahead).id);
      P close = open == P::LParen ? P::RParen : P::RBracket;
      int level = 0;
      for (int k = ahead;; ++k)
      {
        if (at(TokenKind::End, k))
          return -1;
        if (at(open, k))
          ++level;
        else if (at(close, k) && --level == 0)
          return k;
      }
    }

    bool atDescriptorType()
    {
      return atIdent() && at(P::Dot, 1) && atIdent(kwTypeMember, 2) &&
             std::find(descriptorNames.begin(), descriptorNames.end(), tok().id) != descriptorNames.end();
    }

    bool isTemplateTypeName(Type* t) const
    {
      if (!t || t->kind != NodeKind::NamedType)
        return false;
      const QualifiedName& name = static_cast<NamedType*>(t)->name;
      if (name.parts.size() != 1 || name.parts[0].hasTemplateArgs || name.parts[0].special != 0)
        return false;
      for (uint32_t symbol : templateTypeNames)
        if (symbol == name.parts[0].symbol)
          return true;
      return false;
    }

    // The innermost declaration of a name among the local names of the blocks being parsed (localNames): 1 a type, -1 a
    // name of something else, 0 none (a name of the program, or of the function's parameters, which the resolver knows).
    int localNameKind(uint32_t symbol) const
    {
      for (size_t i = localNames.size(); i-- > 0;)
        if (localNames[i].first == symbol)
          return localNames[i].second ? 1 : -1;
      return 0;
    }

    // `count` where a local variable (or a lambda's parameter, ...) of that name is declared: no type, whatever the
    // program's names are.
    bool localValueName(const QualifiedName& name) const
    {
      return name.parts.size() == 1 && !name.global && !name.parts[0].hasTemplateArgs && name.parts[0].special == 0 &&
             localNameKind(name.parts[0].symbol) == -1;
    }

    // `SizeType` where a local `using SizeType = decltype(n);` declares it: a type, as a template's type parameter is.
    bool isLocalTypeName(Type* t) const
    {
      if (!t || t->kind != NodeKind::NamedType)
        return false;
      const QualifiedName& name = static_cast<NamedType*>(t)->name;
      return name.parts.size() == 1 && !name.global && !name.parts[0].hasTemplateArgs && name.parts[0].special == 0 &&
             localNameKind(name.parts[0].symbol) == 1;
    }

    // `i32`, `size_t`: a type's name of one part that only a type has (isNumberTypeName), unless a local value has it.
    bool isNumberTypeNamed(Type* t) const
    {
      if (!t || t->kind != NodeKind::NamedType)
        return false;
      const QualifiedName& name = static_cast<NamedType*>(t)->name;
      return name.parts.size() == 1 && !name.global && !name.parts[0].hasTemplateArgs && name.parts[0].special == 0 &&
             localNameKind(name.parts[0].symbol) != -1 && isNumberTypeName(spelling(toks[t->token]));
    }

    void declareLocal(uint32_t symbol, bool type)
    {
      if (isKpp() && symbol != UINT32_MAX)
        localNames.push_back({symbol, type});
    }

    // The names a local declaration declares, from where it is parsed to the end of its block (localNames).
    void declareLocal(Decl* d)
    {
      if (!d)
        return;
      auto onlyName = [](const QualifiedName& name) { return name.parts.size() == 1 && !name.global ? name.parts[0].symbol : UINT32_MAX; };
      switch (d->kind)
      {
        case NodeKind::UsingAliasDecl:
          declareLocal(static_cast<UsingAliasDecl*>(d)->name, true);
          return;
        case NodeKind::ClassDecl:
          declareLocal(onlyName(static_cast<ClassDecl*>(d)->name), true);
          return;
        case NodeKind::EnumDecl:
        {
          auto* e = static_cast<EnumDecl*>(d);
          declareLocal(onlyName(e->name), true);
          if (!e->isClass) // an unscoped enumeration's enumerators are the block's names too
            for (Decl* x : e->enumerators)
              if (x && x->kind == NodeKind::EnumeratorDecl)
                declareLocal(static_cast<EnumeratorDecl*>(x)->name, false);
          return;
        }
        case NodeKind::VariableDecl:
        {
          auto* v = static_cast<VariableDecl*>(d);
          declareLocal(onlyName(v->name), (v->flags & DF_Typedef) != 0);
          if (!(v->flags & DF_Typedef) && ((v->flags & DF_Constexpr) || (v->type && v->type->kind == NodeKind::ConstType)))
            templateValueNames.push_back(onlyName(v->name));
          for (Expr* b : v->structuredBindings)
            if (b && b->kind == NodeKind::NameExpr)
              declareLocal(onlyName(static_cast<NameExpr*>(b)->name), false);
          return;
        }
        case NodeKind::FunctionDecl:
          declareLocal(onlyName(static_cast<FunctionDecl*>(d)->name), false);
          return;
        case NodeKind::ParamDecl:
          declareLocal(static_cast<ParamDecl*>(d)->name, false);
          return;
        case NodeKind::TemplateParamDecl:
          declareLocal(static_cast<TemplateParamDecl*>(d)->name, static_cast<TemplateParamDecl*>(d)->isType);
          if (static_cast<TemplateParamDecl*>(d)->valueType)
            templateValueNames.push_back(static_cast<TemplateParamDecl*>(d)->name);
          return;
        default:
          return;
      }
    }

    void declareLocals(Span<Decl*> decls)
    {
      for (Decl* d : decls)
        declareLocal(d);
    }

    // Drops the local names declared after it was made, when it goes (a block's, a statement's, a lambda's).
    struct LocalNamesMark
    {
      explicit LocalNamesMark(Parser& p) : parser(p), names(p.localNames.size()), values(p.templateValueNames.size()) {}
      ~LocalNamesMark() { drop(); }

      void drop()
      {
        parser.localNames.resize(names);
        parser.templateValueNames.resize(values);
      }

      Parser& parser;
      size_t names;
      size_t values;
    };

    void parseDeclarationInner(Scope scope, TemplateHeader templ)
    {
      pendingAttributes = carriedAttributes;
      carriedAttributes = 0;
      uint32_t headerFlags = carriedFlags;
      carriedFlags = 0;
      skipAttributes();
      uint32_t start = pos;
      if (at(TokenKind::End))
        return;
      if (isC() && scope == Scope::Class && atIdent() && at(P::Semi, 1) && cTypedefNames.count(tok().id) &&
          currentParent && currentParent->kind == NodeKind::ClassDecl)
      {
        anonymousMemberOfNamedType(static_cast<ClassDecl*>(currentParent), start);
        return;
      }
      if (accept(P::Semi))
      {
        pushDecl(decl<EmptyDecl>(start));
        return;
      }
      if (at(Kw::when_))
      {
        parseWhen(scope);
        return;
      }
      if (isKpp() && atIdent(kwTest) && (scope == Scope::Namespace || scope == Scope::Class) &&
          (at(TokenKind::String, 1) || (atIdent(1) && (at(P::LBrace, 2) || at(P::Colon, 2)))))
      {
        noteWord(pos);
        out.hasTestCode = true;
        parseTest(scope);
        return;
      }
      if (isKpp() && atIdent(kwTest) && (scope == Scope::Namespace || scope == Scope::Class) &&
          (at(TokenKind::Keyword, 1) || (atIdent(1) && (atIdent(2) || at(P::Star, 2) || at(P::Amp, 2) || at(P::ColonColon, 2) || at(P::Less, 2)))))
      {
        noteWord(pos);
        parseTestDeclaration(scope);
        return;
      }
      if (isKpp() && atIdent(kwGenerate) && atIdent(1) && at(P::LBrace, 2) && scope == Scope::Namespace && (currentSuite || !testsEnabled()))
      {
        noteWord(pos);
        parseGenerate();
        return;
      }
      if (isKpp() && atIdent(kwTestSuite) && atIdent(1) && scope == Scope::Namespace &&
          (at(P::LBrace, 2) || atIdent(kwDepends, 2) || atIdent(kwTags, 2)))
      {
        noteWord(pos);
        out.hasTestCode = true;
        parseSuite();
        return;
      }
      if (atMacroName() && !at(P::LParen, 1) && !at(P::ColonColon, 1) && !at(P::Less, 1) &&
          (at(TokenKind::End, 1) || at(P::LBracket, 1) || at(P::RBrace, 1) || at(TokenKind::Directive, 1) ||
           (at(TokenKind::Keyword, 1) && !isDeclStartKeyword(Kw(tok(1).id)))))
      {
        macroUseInKpp(start, "kpp has no macros (design.md 7): a name alone is no declaration");
        MacroDecl* m = decl<MacroDecl>(start);
        m->name = tok().id;
        advance();
        m->endToken = pos;
        pushDecl(m);
        return;
      }
      if (at(Kw::if_) && at(Kw::constexpr_, 1) && scope != Scope::Local)
      {
        parseStaticIf(scope, false);
        return;
      }
      if (at(Kw::template_))
      {
        parseTemplate(scope);
        return;
      }
      // A macro of the C++ the converter reads whose text begins with an explicit specialization's `template<>` (Cycles'
      // ccl_device_template_spec, ParsedFile::specializationMacros): that header, so that what follows specializes the
      // template it names, as the preprocessor makes it (passed over as a macro of specifier words, it declared a function
      // of its own beside the template, whose declaration the conversion then took for a forward one and dropped).
      if (atIdent() && out.isMacroOf(out.specializationMacros, spelling(0), tok().offset) && !at(P::LParen, 1))
      {
        parseTemplate(scope, 0, true);
        return;
      }
      if (at(Kw::namespace_))
      {
        parseNamespace();
        return;
      }
      if (at(Kw::using_))
      {
        parseUsing(templ);
        return;
      }
      if (at(Kw::static_assert_))
      {
        StaticAssertDecl* s = decl<StaticAssertDecl>(start);
        advance();
        expect(P::LParen, "expected '('");
        s->cond = parseAssignment();
        if (accept(P::Comma))
          s->message = parseAssignment();
        expect(P::RParen, "expected ')'");
        expect(P::Semi, "expected ';'");
        pushDecl(s);
        return;
      }
      if (at(Kw::asm_) || (atIdent() && (spelling() == "__asm" || spelling() == "__asm__")))
      {
        advance();
        if (at(P::LParen))
          skipBalanced();
        else if (at(P::LBrace))
          skipBalanced();
        accept(P::Semi);
        pushDecl(decl<AsmDecl>(start));
        return;
      }
      if (at(Kw::extern_) && at(TokenKind::String, 1))
      {
        // extern "C" { ... } or extern "C" decl
        advance();
        bool savedExternC = externC;
        noSplice();
        externC = spelling() == "\"C\"";
        advance();
        if (atIdent(kwImport) && at(TokenKind::String, 1))
        {
          noteWord(pos);
          ImportDecl* imp = decl<ImportDecl>(start);
          out.asksForC = true;
          advance();
          imp->pathToken = pos;
          noSplice();
          advance();
          expect(P::Semi, "expected ';' after import");
          externC = savedExternC;
          pushDecl(imp);
          return;
        }
        // `extern "C" define UNICODE;`, `extern "C" define WINVER = 0x0A00;`: a macro the C headers the program
        // imports are preprocessed with (design.md 5), the whole program's wherever it is written.
        if (isKpp() && atIdent(kwDefine) && atIdent(1))
        {
          noteWord(pos);
          ImportDecl* def = decl<ImportDecl>(start);
          out.asksForC = true;
          def->isDefine = true;
          advance();
          def->pathToken = pos;
          advance();
          if (accept(P::Assign))
          {
            if (at(P::Semi))
              error("expected the value after `extern \"C\" define NAME =`");
            while (!at(P::Semi) && !at(TokenKind::End))
              advance();
          }
          expect(P::Semi, "expected ';' after `extern \"C\" define NAME` or its value");
          def->endToken = pos;
          externC = savedExternC;
          pushDecl(def);
          return;
        }
        if (at(P::LBrace))
        {
          // (attributes before the braces are no declaration's: an error, as C++'s, not dropped)
          if (pendingAttributes)
            errorAt(start, "attributes before extern \"C\" { ... } are no declaration's: write them on the declarations inside it");
          advance();
          while (!at(P::RBrace) && !at(TokenKind::End))
            parseDeclaration(scope);
          expect(P::RBrace, "expected '}'");
          externC = savedExternC;
          return;
        }
        size_t mark = scratch.size();
        // (attributes before it are its declaration's, as before a file's `private`: `[[noreturn]] extern "C" void
        // stop(int code)`, which the C conversion writes for `__attribute__((noreturn)) void stop(int code)`, giving the
        // function C's linkage after its attributes; until 2026-12-03 they were dropped)
        carriedAttributes |= pendingAttributes;
        parseDeclarationInner(scope, templ);
        externC = savedExternC;
        // `extern "C" const IID IID_X;` declares a variable defined elsewhere, as `extern` does
        // (inside `extern "C" { ... }` one without the word is a definition).
        for (size_t i = mark; i < scratch.size(); ++i)
          if (auto* d = static_cast<Decl*>(scratch[i]); d && d->kind == NodeKind::VariableDecl && !static_cast<VariableDecl*>(d)->init)
            d->flags |= DF_Extern;
        return;
      }
      if (at(Kw::public_) || at(Kw::private_) || at(Kw::protected_))
      {
        if (at(P::Colon, 1))
        {
          if (!at(Kw::public_) && inStruct())
            out.structRule.push_back({pos, "a struct's members are all public (a struct is a public value type, design.md \"struct and class\"): make it a class"});
          currentAccess = at(Kw::public_) ? Access::Public : at(Kw::private_) ? Access::Private : Access::Protected;
          currentAudience = LabelAudience();
          advance();
          advance();
          return;
        }
        // `private(class):` is `private:`; `private(file):`, `private(package):`, `private(library):` and a list of functions
        // and classes, `private(Belt::drop, Crane):`, make the members below private to their class and to that audience
        // (design.md 15)
        if (int end = (isKpp() && scope == Scope::Class && at(Kw::private_) && at(P::LParen, 1)) ? audienceEnd(1) : 0;
            end && at(P::Colon, end))
        {
          uint32_t label = pos;
          if (inStruct())
            out.structRule.push_back({pos, "a struct's members are all public (a struct is a public value type, design.md \"struct and class\"): make it a class"});
          advance();
          currentAudience = LabelAudience();
          uint16_t list = 0;
          switch (readAudience(list))
          {
            case Audience::Class:
            case Audience::Bad:
              break;
            case Audience::File:
              currentAudience.audience = AUDIENCE_File;
              break;
            case Audience::Package:
              currentAudience.audience = AUDIENCE_Package;
              break;
            case Audience::Library:
              currentAudience.audience = AUDIENCE_Library;
              break;
            case Audience::List:
              currentAudience = LabelAudience{AUDIENCE_List, list};
              break;
            case Audience::Namespace:
              out.diagnostics.push_back({label, "private(namespace) is a namespace's declaration's audience, not a class's label's: write "
                                                "private: (design.md 15)"});
              break;
          }
          currentAccess = Access::Private;
          advance();
          return;
        }
      }
      if (at(Kw::concept_))
      {
        // concept Name = constraint-expr;
        advance();
        VariableDecl* v = decl<VariableDecl>(start);
        v->flags |= DF_Constexpr;
        if (!parseQualifiedName(v->name, false, false))
          error("expected concept name");
        expect(P::Assign, "expected '='");
        if (templ.requiresClause)
          errorAt(templ.requiresClause->token, "a concept has no requires clause: its definition is its constraint ([temp.concept] 4)");
        setTemplateParams(v, templ.params);
        v->isTemplate = templ.present;
        // The parameters of a requires-expression in it (`requires(const T& value)`) belong to the
        // concept: their types name its template parameters.
        Decl* savedParent = currentParent;
        currentParent = v;
        v->init = parseAssignment();
        currentParent = savedParent;
        expect(P::Semi, "expected ';'");
        pushDecl(v);
        return;
      }

      // Specifiers.
      uint32_t flags = 0;
      parseDeclSpecifiers(flags);
      if ((flags & DF_Friend) && (atIdent() || at(P::ColonColon)))
      {
        // `friend Description;`: a friend class named without the keyword, the same declaration
        // as `friend class Description;` (and as little of a member as that one).
        uint32_t save = pos;
        ClassDecl* c = decl<ClassDecl>(pos);
        c->keyword = Kw::class_;
        c->flags |= flags;
        c->friendByName = true;
        if (parseQualifiedName(c->name, true, false) && at(P::Semi))
        {
          advance();
          pushDecl(c);
          return;
        }
        restore(save);
      }
      if (at(Kw::using_))
      {
        parseUsing(templ);
        return;
      }
      if (at(Kw::template_))
      {
        parseTemplate(scope, flags);
        return;
      }
      if (at(Kw::namespace_))
      {
        parseNamespace((flags & DF_Inline) != 0);
        return;
      }
      if (at(Kw::static_assert_) || (at(Kw::extern_) && at(TokenKind::String, 1)))
      {
        parseDeclarationInner(scope, templ);
        return;
      }

      // Class / enum definitions (which may be followed by declarators). `const struct { ... }
      // passes[] {...};`: the const is the declarators' (or, when the class is only named, the
      // type's: `const struct Point* p`).
      if (at(Kw::const_) && (at(Kw::class_, 1) || at(Kw::struct_, 1) || at(Kw::union_, 1) || at(Kw::enum_, 1)))
      {
        advance();
        pendingConst = true;
      }
      if (at(Kw::class_) || at(Kw::struct_) || at(Kw::union_))
      {
        if (parseClassOrElaborated(scope, flags, templ))
          return;
      }
      else if (at(Kw::enum_))
      {
        if (parseEnumOrElaborated(scope, flags, templ))
          return;
      }

      // UnitTest++'s `SUITE(Name) { ... }` in the C++ tests the converter reads: the namespace
      // SuiteName it expands to, its declarations parsed as any namespace's (so that the
      // converter's typed rules reach the tests, and `SuiteName::x` resolves), not skipped as
      // the macro invocation below. (In kpp both are macros' uses, errors.)
      if (!isKpp() && scope == Scope::Namespace && atIdent(kwSuite) && at(P::LParen, 1) && atIdent(2) && at(P::RParen, 3) &&
          at(P::LBrace, 4))
      {
        uint32_t start = pos;
        NamespaceDecl* ns = decl<NamespaceDecl>(start);
        ns->name = symbols.intern("Suite" + std::string(symbols.name(tok(2).id)));
        NamePart part;
        part.symbol = ns->name;
        ns->nested.parts.data = arena.array(&part, 1);
        ns->nested.parts.count = 1;
        for (int k = 0; k < 4; ++k)
          advance();
        expect(P::LBrace, "expected '{' after SUITE(...)");
        Decl* savedParent = currentParent;
        Access savedAccess = currentAccess;
        currentParent = ns;
        currentAccess = Access::Default;
        size_t mark = scratch.size();
        while (!at(P::RBrace) && !at(TokenKind::End))
          parseDeclaration(Scope::Namespace);
        ns->decls = makeSpan<Decl*>(mark);
        currentParent = savedParent;
        currentAccess = savedAccess;
        expect(P::RBrace, "expected '}' to close SUITE(...)");
        pushDecl(ns);
        return;
      }
      // A test of a C++ test framework, in the C++ the converter reads (testMacro): its body.
      if (!isKpp() && scope == Scope::Namespace && atMacroName() && at(P::LParen, 1))
        if (const TestMacro* test = testMacro(spelling(0)); test && parseTest(*test))
          return;

      // Macro invocation used as a declaration: MACRO(...) ; or MACRO(...) { ... }
      if (atMacroName() && at(P::LParen, 1) && !(scope == Scope::Class && tok().id == currentClassName))
      {
        uint32_t save = pos;
        uint32_t name = tok().id;
        advance();
        skipBalanced();
        if (at(P::Semi) || at(P::RBrace) || atMacroName() || at(TokenKind::Keyword) || at(TokenKind::End) ||
            (atIdent() && !at(P::LParen, 1) && !at(P::ColonColon, 1) && !at(P::Less, 1)) || at(P::LBrace) ||
            (at(P::LBracket) && at(P::LBracket, 1)))
        {
          if (at(P::LBrace))
            skipBalanced();
          accept(P::Semi);
          macroUseInKpp(start, "kpp has no macros (design.md 7): a call is no declaration");
          MacroDecl* m = decl<MacroDecl>(start);
          m->name = name;
          m->endToken = pos;
          pushDecl(m);
          return;
        }
        restore(save);
      }
      // In the C or C++ the converter reads, a call of a name in any case at namespace scope that no declaration goes on
      // after (the next declaration's keyword or name follows, another such call, or the file's end): a macro's use that
      // defines functions, which the conversion writes out. zstd's cpu.h, `C(sse3, 0)` of `#define C(name, bit) X(name,
      // f1c, bit)`, X a function's definition, and SDL's `SDL_EGL_MakeCurrent_impl(X11)`. (Not before a `;` or a brace: C's
      // `main() {` is a function.)
      if (!isKpp() && scope == Scope::Namespace && atIdent() && at(P::LParen, 1) && !spelling().starts_with("__"))
      {
        uint32_t save = pos;
        uint32_t name = tok().id;
        advance();
        skipBalanced();
        if (at(TokenKind::End) || at(TokenKind::Keyword) || (atIdent() && !at(P::ColonColon, 1) && !at(P::Less, 1)))
        {
          MacroDecl* m = decl<MacroDecl>(start);
          m->name = name;
          m->endToken = pos;
          pushDecl(m);
          return;
        }
        restore(save);
      }
      // Bare ALL_CAPS macro statement at class/namespace scope: `MACRO;` or `MACRO` on its own line.
      if (atMacroName() && at(P::Semi, 1))
      {
        macroUseInKpp(start, "kpp has no macros (design.md 7): a name alone is no declaration");
        MacroDecl* m = decl<MacroDecl>(start);
        m->name = tok().id;
        advance();
        advance();
        m->endToken = pos;
        pushDecl(m);
        return;
      }

      // Constructor / destructor / conversion operator: a name followed by '(' with no type.
      Type* type = nullptr;
      {
        uint32_t save = pos;
        QualifiedName name;
        size_t mark = scratch.size();
        if (parseQualifiedName(name, true) && at(P::LParen))
        {
          // A member of the class's own type whose declarator is in parentheses, `State (*next)(State, int);`, `State
          // (State::*step)(int);`, is no constructor, whose parameters never begin with a `*` or `&` (abseil's hash.h,
          // `HashState (*run_combine_unordered_)(HashState state, ...);`: "expected parameter type (at '*')" until
          // 2026-12-22).
          bool memberInParentheses = scope == Scope::Class && name.parts.size() == 1 && name.last().special == 0 &&
                                     (at(P::Star, 1) || at(P::Amp, 1) || at(P::AndAnd, 1) || memberPointerAhead(1) > 0);
          if (!memberInParentheses && (isConstructorLikeName(name, scope) ||
                                       (scope == Scope::Namespace && name.parts.size() >= 2 && constructorByAliasAhead(templ))))
          {
            Declarator d;
            d.name = name;
            parseFunctionSuffix(d);
            finishFunction(start, nullptr, d, flags, templ, scope);
            return;
          }
          if ((templ.present || scope == Scope::Namespace) && deductionGuideAhead())
          {
            // `template<typename... Ts> Overload(Ts...) -> Overload<Ts...>;`: a deduction guide,
            // which class template argument deduction tries beside the constructors.
            DeductionGuideDecl* g = decl<DeductionGuideDecl>(start);
            g->name = name;
            setTemplateParams(g, templ.params);
            g->isTemplate = templ.present;
            g->requiresClause = templ.requiresClause;
            adoptRequiresParams(g->requiresClause, g);
            g->flags |= flags & DF_Explicit;
            Declarator d;
            d.name = name;
            parseFunctionSuffix(d);
            g->flags |= d.flags & DF_Variadic;
            g->params = d.params;
            g->target = d.trailingReturn;
            if (!g->target)
              error("expected the class type the deduction guide gives");
            expect(P::Semi, "expected ';' after the deduction guide");
            pushDecl(g);
            return;
          }
        }
        restore(save);
        scratch.resize(mark);
      }

      type = parseType();
      if (!type)
      {
        error("expected declaration");
        return;
      }
      parseDeclSpecifiers(flags, true); // C++ lets them follow the type: `float static f()`, `void inline g()`, `const static int x[]`
      if (pendingConst || pendingVolatile)
      {
        // (the base type's, under the pointer: `const static char* name` is a `const char*`)
        Type* base = stripSuffixes(type);
        ConstType* c = node<ConstType>(start);
        c->inner = base;
        c->isConst = pendingConst;
        c->isVolatile = pendingVolatile;
        type = rebase(type, base, c);
        pendingConst = false;
        pendingVolatile = false;
      }
      // Declarators.
      Type* baseType = stripSuffixes(type);
      bool first = true;
      for (;;)
      {
        Declarator d;
        d.type = first ? type : baseType;
        typedefDeclarators = (flags & DF_Typedef) != 0;
        externDeclarators = (flags & DF_Extern) != 0;
        parseDeclarator(d, scope);
        typedefDeclarators = false;
        externDeclarators = false;
        if (inRecovery)
          return;
        // `Buf;`, `const Buf*;`: a type and no name declares nothing, which C++ makes ill-formed
        // ([dcl.dcl]); an unnamed bitfield (`int : 3;`) and a structured binding are declarations.
        if (first && d.name.empty() && !d.isFunction && !d.bitfield && d.structuredBindings.empty() && scope != Scope::Local &&
            !conditionMode && !isC())
          out.diagnostics.push_back({start, "the declaration declares nothing"});
        first = false;
        if (d.isFunction && (flags & DF_Typedef))
          functionTypeOfDeclarator(d, start); // `typedef void WriteFunc(void* context, int size);`: an alias of the function type
        if (d.isFunction)
        {
          finishFunction(start, d.type, d, flags, templ, scope);
          return;
        }
        VariableDecl* v = decl<VariableDecl>(start);
        v->type = d.type;
        v->name = d.name;
        takeDeclaratorAttributes(v, d);
        if (scope == Scope::Local && v->name.parts.size() == 1 && v->name.parts[0].symbol == kwUnderscore)
        {
          // `_`: an unnamed local that lives to the end of the scope; every `_` is a distinct object.
          NamePart part;
          part.symbol = symbols.intern("_" + std::to_string(numberedLocals++));
          v->name.parts = makeSpanOf(std::vector<NamePart>{part});
          v->attributes |= ATTR_MaybeUnused; // (unnamed: nothing uses it by name, Walker::checkUnusedNames)
        }
        v->flags |= flags | d.flags;
        numberLocal(v, scope);
        v->bitfield = d.bitfield;
        // `constexpr T x = ...;` in a class without static: ill-formed in C++, an error here. Until
        // 2026-11-23 kpp took it for a data member, silently, and two of the class's own type made each
        // object hold more of it, their evaluation never ending (kovarex's SurfaceIndex: the build hung).
        // `static constexpr` declares the class's constant.
        // (with the specifiers a template's header is followed by, which parseTemplate read and adds once this returns:
        // `template<typename T> static bool constexpr fail{false};`, the type before constexpr, was refused until 2026-12-20,
        // and the class's later members dropped with it; Unreal's FPCGGraphParameterExtension)
        if (scope == Scope::Class && ((v->flags | headerFlags) & DF_Constexpr) && !((v->flags | headerFlags) & (DF_Static | DF_Typedef)))
          error("a constexpr data member must be static: `static constexpr` declares the class's constant");
        if (pendingAttributes & ATTR_NoUniqueAddress)
        {
          if (scope != Scope::Class || ((v->flags | headerFlags) & (DF_Static | DF_Typedef)) || v->bitfield)
            error("[[no_unique_address]] is for a data member that is no bit field");
          v->attributes |= ATTR_NoUniqueAddress;
        }
        v->attributes |= pendingAttributes & ATTR_MaybeUnused; // (nothing need use it: Walker::checkUnusedNames)
        v->structuredBindings = d.structuredBindings;
        setTemplateParams(v, templ.params);
        v->isTemplate = templ.present;
        // (until 2026-11-10 dropped: a constrained partial specialization matched every argument, silently)
        v->requiresClause = templ.requiresClause;
        adoptRequiresParams(v->requiresClause, v);
        // A variable template's initializer belongs to it, as a concept's does: the parameters of
        // a requires-expression in it (`requires (T& t) { t.begin(); }`) name its parameters. And so does that of a static
        // member defined outside its class (`i32 Belt::length = [] {...}();`): what a lambda in it declares is in the class
        // (GlobalScope::Impl::classAroundInitializer).
        Decl* savedParent = currentParent;
        if ((templ.present && !templ.params.empty()) || (scope != Scope::Local && v->name.parts.size() > 1))
          currentParent = v;
        parseInitializer(v);
        currentParent = savedParent;
        pushDecl(v);
        if (accept(P::Comma))
          continue;
        if (conditionMode && at(P::RParen))
          break;
        if (!expect(P::Semi, "expected ';' after declaration"))
          return;
        break;
      }
    }

    // The alignment and packing GCC's attributes in its declarator give a variable (pushDecl adds its declaration's).
    void takeDeclaratorAttributes(VariableDecl* v, const Declarator& d)
    {
      v->alignment = d.gnuAlignment;
      if (d.gnuPacked)
        v->attributes |= ATTR_Packed;
      v->weak = d.gnuWeak;
    }

    Type* stripSuffixes(Type* t)
    {
      for (;;)
      {
        if (t->kind == NodeKind::PointerType)
          t = static_cast<PointerType*>(t)->pointee;
        else if (t->kind == NodeKind::LRefType)
          t = static_cast<LRefType*>(t)->referenced;
        else if (t->kind == NodeKind::RRefType)
          t = static_cast<RRefType*>(t)->referenced;
        else if (t->kind == NodeKind::ConstType && static_cast<ConstType*>(t)->inner->kind == NodeKind::PointerType)
          t = static_cast<ConstType*>(t)->inner;
        else
          return t;
      }
    }

    bool isConstructorLikeName(const QualifiedName& name, Scope scope) const
    {
      const NamePart& last = name.last();
      if (last.special == 1 || last.special == 3)
        return true;
      if (last.special == 2)
        return false;
      if (name.parts.size() >= 2 && name.parts[name.parts.size() - 2].symbol == last.symbol)
        return true;
      if (scope == Scope::Class && name.parts.size() == 1 && last.symbol == currentClassName)
        return true;
      // A kpp enum's constructor (kovarex, 2026-11-11): `Direction() { this = None; }` in its body.
      if (scope == Scope::Enum && name.parts.size() == 1 && currentParent && currentParent->kind == NodeKind::EnumDecl &&
          !static_cast<EnumDecl*>(currentParent)->name.empty() && last.symbol == static_cast<EnumDecl*>(currentParent)->name.last().symbol)
        return true;
      return false;
    }

    // At the `(` after a qualified name that no type stands before, at namespace scope: whether a constructor is declared
    // there whose class an alias names, `template<> FragmentRegistry::Registry() : kind(7) {}` with `using FragmentRegistry
    // = Registry<Fragment>;` (Unreal's MassBitSetRegistry.cpp; until 2026-12-22 "the declaration declares nothing"). Its body
    // or initializers follow the parameters, or a `;` where it declares a specialization.
    bool constructorByAliasAhead(const TemplateHeader& templ) const
    {
      int end = afterBalanced(0);
      if (end && at(Kw::noexcept_, end))
        end = at(P::LParen, end + 1) ? afterBalanced(end + 1) : end + 1;
      return end && (at(P::LBrace, end) || at(P::Colon, end) || at(Kw::try_, end) || (at(P::Semi, end) && templ.present && templ.params.empty()));
    }

    // kpp's contextual specifiers (implicit, both_const, accumulate) are specifiers only before a
    // type, a name or another specifier, as `config` is; followed by anything else (`=`, `;`, `,`,
    // `)`, `[`, `{`, `:`, `(`, `::`) the word is the declaration's own name, as C++ reads
    // `int implicit = 3;` or `auto accumulate = f;` (read as the specifier until 2026-11-05, which
    // declared a variable without a name: a call `accumulate(3, 4)` went to a global function)
    bool atContextualSpecifier(uint32_t keyword) const
    {
      return atIdent(keyword) && (at(TokenKind::Identifier, 1) || at(TokenKind::Keyword, 1));
    }

    // At `implicit(` that is the specifier `implicit(cond)` (kovarex, 2026-11-07): after its balanced
    // parentheses comes the rest of a declaration, a name or a keyword, never a call's `;` or operator.
    bool atImplicitCondition() const
    {
      if (!atIdent(kwImplicit) || !at(P::LParen, 1))
        return false;
      int level = 0;
      for (int ahead = 1;; ++ahead)
      {
        const Token& t = tok(ahead);
        if (t.getKind() == TokenKind::End)
          return false;
        if (t.is(P::LParen))
          ++level;
        else if (t.is(P::RParen) && --level == 0)
          return tok(ahead + 1).getKind() == TokenKind::Identifier || tok(ahead + 1).getKind() == TokenKind::Keyword;
      }
    }

    // Whether cv-qualifiers here come before a specifier, `const static int x`, `volatile static float f`: they are the type's.
    bool atQualifiersBeforeSpecifier()
    {
      int k = 0;
      while (at(Kw::const_, k) || at(Kw::volatile_, k))
        ++k;
      return k > 0 && (at(Kw::static_, k) || at(Kw::inline_, k) || at(Kw::constexpr_, k) || at(Kw::extern_, k) ||
                       at(Kw::thread_local_, k) || at(Kw::mutable_, k) || at(Kw::virtual_, k));
    }

    void parseDeclSpecifiers(uint32_t& flags, bool typeBefore = false)
    {
      bool sawImplicit = false, sawExplicit = false;
      for (;;)
      {
        skipAttributes();
        if (atQualifiersBeforeSpecifier())
        {
          // `const static int x`: the const belongs to the type, read after the specifiers (`const virtual bool f() const`
          // too: until 2026-12-02 "expected declaration", spec classes/const_before_virtual_is_the_return_type); so does a
          // volatile, `volatile static float f;` (Unreal's UnrealMathTest.cpp; until 2026-12-20 "expected declaration")
          while (at(Kw::const_) || at(Kw::volatile_))
          {
            (at(Kw::const_) ? pendingConst : pendingVolatile) = true;
            advance();
          }
        }
        else if (accept(Kw::static_)) flags |= DF_Static;
        else if (accept(Kw::virtual_)) flags |= DF_Virtual;
        else if (accept(Kw::inline_)) flags |= DF_Inline;
        else if (accept(Kw::constexpr_)) flags |= DF_Constexpr;
        else if (accept(Kw::consteval_)) flags |= DF_Consteval;
        else if (accept(Kw::constinit_)) {} // (constinit asks for a constant initializer, and makes nothing const: it was constexpr, so `counter += 1` was "assignment to a const value")
        else if (accept(Kw::friend_)) flags |= DF_Friend;
        else if (accept(Kw::extern_)) flags |= DF_Extern;
        else if (accept(Kw::mutable_)) flags |= DF_Mutable;
        else if (accept(Kw::thread_local_)) flags |= DF_ThreadLocal;
        else if (!isKpp() && atIdent() && tok().id == kwGnuThread)
        {
          // GCC's spelling of thread_local, in C and C++ (Unreal's Unix code: `__thread uint32 FUnixTLS::ThreadIdTLS`),
          // which the converter writes as thread_local (knownMacros); until 2026-12-07 a type's name, "expected ';'
          // after declaration"
          advance();
          flags |= DF_ThreadLocal;
        }
        else if (accept(Kw::typedef_)) flags |= DF_Typedef;
        else if (accept(Kw::register_)) flags |= DF_Register;
        else if (accept(Kw::export_)) flags |= DF_Export;
        else if (atContextualSpecifier(kwImplicit) || atImplicitCondition())
        {
          uint32_t mark = pos;
          noteWord(pos);
          advance();
          if (sawImplicit)
            out.diagnostics.push_back({mark, "implicit is written twice: remove `implicit`"});
          else if (sawExplicit)
            out.diagnostics.push_back({pendingConversionMark, "a function is implicit or explicit, not both: remove `explicit`"});
          sawImplicit = true;
          flags |= DF_Implicit;
          pendingConversionMark = mark;
          if (at(P::LParen))
          {
            // implicit(condition): it converts while the condition holds, C++'s explicit(!condition) (kovarex,
            // 2026-11-07: the positive form replaces explicit(cond)); kept as that explicit condition.
            advance();
            Expr* condition = parseExpression();
            expect(P::RParen, "expected ')' after the implicit condition");
            UnaryExpr* no = node<UnaryExpr>(mark);
            no->operand = condition;
            no->op = uint32_t(P::Bang);
            no->isKeyword = false;
            no->postfix = false;
            pendingExplicitCondition = no;
            flags |= DF_Explicit;
          }
        }
        else if (atContextualSpecifier(kwBothConst)) { noteWord(pos); advance(); flags |= DF_BothConst; }
        else if (atContextualSpecifier(kwAccumulate)) { noteWord(pos); advance(); flags |= DF_Accumulate; }
        else if (atIdent(kwConditional) && at(P::LParen, 1))
        {
          noteWord(pos);
          // conditional(expr): the function exists only while expr, a config constant, is true.
          advance();
          advance();
          pendingCondition = parseExpression();
          expect(P::RParen, "expected ')' after the condition");
        }
        else if (at(Kw::explicit_))
        {
          if (sawImplicit)
            out.diagnostics.push_back({pos, "a function is implicit or explicit, not both: remove `explicit`"});
          else if (sawExplicit)
            out.diagnostics.push_back({pos, "explicit is written twice: remove `explicit`"});
          sawExplicit = true;
          if (!sawImplicit)
            pendingConversionMark = pos;
          advance();
          flags |= DF_Explicit;
          if (at(P::LParen))
          {
            // explicit(condition): explicit only while the condition, a template parameter usually, is true.
            advance();
            pendingExplicitCondition = parseExpression();
            expect(P::RParen, "expected ')' after the explicit condition");
          }
        }
        else if (skipMacroSpecifier(typeBefore))
        {
        }
        else
          return;
      }
    }

    // --- declarators ---

    // `auto`, possibly under `const` and `&`/`&&`: the type a structured binding is declared with.
    static bool autoUnderRefs(Type* t)
    {
      while (t)
      {
        if (t->kind == NodeKind::LRefType)
          t = static_cast<LRefType*>(t)->referenced;
        else if (t->kind == NodeKind::RRefType)
          t = static_cast<RRefType*>(t)->referenced;
        else if (t->kind == NodeKind::ConstType)
          t = static_cast<ConstType*>(t)->inner;
        else
          break;
      }
      return t && t->kind == NodeKind::AutoType;
    }

    // A declarator in parentheses, at its `(`: `(*name)`, `(&name)`, `(C::*name)`, `(**name)`, `(*&name)`,
    // `(*(*name)(int))`, `(*(name))`, `(*name[2])`, `(*name(bool))`, or the same with no name. What the
    // parentheses hold wraps what follows them: d.type comes in as the type before them, the type written
    // inside is built on it, and that base is then replaced by the base with the suffixes after the
    // parentheses, a function's parameters or an array's bounds (`int (**f)(int)` is a pointer to a
    // pointer to the function, `int (*const a[2])[3]` an array of const pointers to arrays, and
    // `int (*(*f)(int))(char)` nests: the inner call of this handles `(*f)(int)` on `int*`).
    void parseParenthesizedDeclarator(Declarator& d, Scope scope)
    {
      Type* base = d.type;
      advance();
      Type* inner = parseTypeSuffixes(base);
      if (at(P::Ellipsis) && !d.ofParameter)
        errorAt(pos, "only a parameter is a pack: `...` inside a declarator's parentheses, `void (*... callbacks)(Ts)`, declares one");
      if (accept(P::Ellipsis))
        d.isPack = true;
      if (at(P::LParen))
      {
        d.type = inner;
        parseParenthesizedDeclarator(d, scope);
        inner = d.type;
        d.type = base;
      }
      else
      {
        if (atIdent(0) && (at(P::ColonColon, 1) || memberPointerAhead(0) > 0))
        {
          // Pointer to member `( C::* name )`, or a qualified name, `int (*S::table)(int)`.
          QualifiedName q;
          parseQualifiedName(q, true, false);
          if (accept(P::Star))
          {
            MemberPointerType* m = node<MemberPointerType>(pos);
            NamedType* cls = node<NamedType>(pos);
            cls->name = q;
            m->classType = cls;
            m->pointee = inner;
            inner = parseTypeSuffixes(m);
          }
          else
            d.name = q;
        }
        if (d.name.empty() && (atIdent() || at(P::ColonColon)))
          parseQualifiedName(d.name, true);
        // `int (*choose(bool up))(int)`: a function's own parameters inside the parentheses, the
        // ones after them its result's (a pointer to a function); was "expected ')' in declarator".
        if (at(P::LParen) && !d.name.empty())
        {
          d.isFunction = true;
          parseFunctionSuffix(d);
        }
        // Array suffix inside the parens.
        inner = parseArraySuffixes(inner);
      }
      if (!expect(P::RParen, "expected ')' in declarator"))
        return;
      if (at(P::LParen) && inner == base)
      {
        // `int ((name))(int)`: nothing inside the parentheses but the name.
        if (!d.isFunction && !d.name.empty() && looksLikeParameterList(scope))
        {
          d.isFunction = true;
          parseFunctionSuffix(d);
        }
        return;
      }
      if (at(P::LParen))
      {
        Declarator suffix;
        suffix.type = base;
        suffix.ofType = true;
        parseFunctionSuffix(suffix);
        if (suffix.trailingReturn)
          suffix.type = suffix.trailingReturn; // `auto (*f)(int) -> int`
        functionTypeOfDeclarator(suffix, pos);
        d.type = rebase(inner, base, suffix.type);
      }
      else if (at(P::LBracket))
      {
        // `const T (&array)[N]`, `int (*rows)[4]`: the bound belongs to the element type, which
        // the reference or pointer inside the parentheses then wraps (not an array of them).
        d.type = rebase(inner, base, parseArraySuffixes(base));
      }
      else
        d.type = inner;
    }

    // A declarator (parseDeclaratorParts). GCC's aligned and packed attributes written in it, after its name or bounds,
    // are its own (d.gnuAlignment, d.gnuPacked), not the declaration's, which the declarators after it keep:
    // `int a __attribute__((aligned(16))), b;` aligns a only, as C does.
    void parseDeclarator(Declarator& d, Scope scope)
    {
      Expr* alignment = pendingAlignment;
      Expr* gnuAlignment = std::exchange(pendingGnuAlignment, nullptr);
      bool gnuPacked = std::exchange(pendingGnuPacked, false);
      bool gnuWeak = std::exchange(pendingGnuWeak, false);
      parseDeclaratorParts(d, scope);
      if (pendingGnuAlignment)
      {
        d.gnuAlignment = pendingGnuAlignment;
        pendingAlignment = alignment;
      }
      d.gnuPacked = pendingGnuPacked;
      d.gnuWeak = pendingGnuWeak;
      pendingGnuWeak = gnuWeak;
      pendingGnuAlignment = gnuAlignment;
      pendingGnuPacked = gnuPacked;
    }

    void parseDeclaratorParts(Declarator& d, Scope scope)
    {
      d.type = parseTypeSuffixes(d.type, d.ofParameter ? &d.isPack : nullptr);
      skipAttributes();
      // C headers parenthesise function names to suppress macro expansion:
      //   int (lua_gettop) (lua_State *L);
      // Strip the wrapping parens so the name is parsed normally.
      // (and `int (x) = 3;`, and a typedef's function type: `typedef void (WriteFunc)(Writer& w);`, Unreal's
      // MemoryLayout.h; and C the converter reads, whose `T (name)(...)` declares a function as a header's does, never a
      // variable C++ would initialize, also with a macro in capitals before the name, which is nothing there as it is
      // outside parentheses below: libpng's `png_uint_32 (PNGAPI png_get_uint_32)(png_const_bytep buf)` beside its
      // `png_uint_32 PNGAPI png_get_uint_31(...)`)
      int macro = out.cSource && at(P::LParen) && atMacroName(1) && atIdent(2) ? 1 : 0;
      // (and a local's, `typename T::Type (x);`, which C++ reads as a declaration, typenameCastAhead)
      bool local = scope == Scope::Local && (at(P::Semi, 3) || at(P::Comma, 3) || at(P::LBrace, 3));
      if ((isC() || at(P::Assign, 3) || local || (typedefDeclarators && at(P::LParen, 3)) || (out.cSource && at(P::LParen, 3 + macro))) &&
          at(P::LParen) && atIdent(1 + macro) && at(P::RParen, 2 + macro))
      {
        advance();           // skip '('
        if (macro)
          advance();
        parseQualifiedName(d.name, true); // consume the function name
        advance();           // skip ')'
        skipAttributes();
        if (at(P::LParen) && !d.name.empty())
        {
          if (looksLikeParameterList(scope))
          {
            d.isFunction = true;
            parseFunctionSuffix(d);
          }
        }
        // (a parameter's `It(hint) = It()`: its name in parentheses, which the walk checks names no type, as below)
        d.nameInParentheses = &d == parameterDeclarator && !d.isFunction && d.name.parts.size() == 1;
        return;
      }
      // A function's name in parentheses in the C++ the converter reads, `static T (min)()` or `T (Limits<T>::max)()`: C++
      // code keeps min and max from Windows' macros so (Eigen's NumTraits and array methods), and its macros write an operator's
      // so (`(operator-)(const T& x) const`); the parentheses change nothing else. In a body `T (name)(args)` is a call of what `T(name)` gives, which the statement's guess tells.
      if (dialect == Dialect::Cpp && !isC() && scope != Scope::Local && at(P::LParen) && (atIdent(1) || at(P::ColonColon, 1) || at(Kw::operator_, 1)))
      {
        uint32_t save = pos;
        size_t mark = scratch.size();
        advance(); // (
        if (parseQualifiedName(d.name, true) && at(P::RParen) && at(P::LParen, 1))
        {
          advance(); // )
          if (looksLikeParameterList(scope))
          {
            d.isFunction = true;
            parseFunctionSuffix(d);
          }
          return;
        }
        restore(save);
        scratch.resize(mark);
        d.name = {};
      }
      // A name and its bounds in parentheses, which change nothing: `BoundVert *(r_internal[3])` is an array of three
      // pointers, as `BoundVert *r_internal[3]` is (Blender's bmesh_bevel.cc, a parameter of find_face_internal_boundverts;
      // until 2026-12-15 "expected ')' after parameters (at '(')"). What follows the `)` ends the declarator.
      if (int after = parenthesizedNameWithBounds(0);
          after && (at(P::Comma, after) || at(P::RParen, after) || at(P::Assign, after) || at(P::Semi, after)))
      {
        advance(); // (
        parseQualifiedName(d.name, true);
        d.type = parseArraySuffixes(d.type);
        advance(); // )
        return;
      }
      // A parameter's name in parentheses, `const_iterator(hint)` (abseil's btree_container.h, whose macros write a hint
      // parameter so, the call they pass it to reading the same text as a cast; until 2026-12-20 "expected ')' after
      // parameters (at '(')"). C++ reads `T(x)` there as the parameter `T x` where x names no type, and as an unnamed
      // parameter of the function type T(x) where it does ([dcl.ambig.res] 3). The parse, which knows no types, reads the
      // name; the walk refuses it where the name is a type (walkParam), so neither reading is silent. A function's parameters
      // after the parentheses make it a parameter of that function type: Blender's `bool(cleanup_check_cb)(ImBuf *ibuf, void
      // *userkey, void *userdata)` (IMB_cache.hh; until 2026-12-22 "expected ')' after parameters (at '(')").
      if (&d == parameterDeclarator && at(P::LParen) && atIdent(1) && at(P::RParen, 2) &&
          (at(P::Comma, 3) || at(P::RParen, 3) || at(P::LParen, 3)))
      {
        advance(); // (
        parseQualifiedName(d.name, true);
        advance(); // )
        d.nameInParentheses = true;
        if (at(P::LParen))
        {
          d.isFunction = true;
          parseFunctionSuffix(d);
        }
        return;
      }
      // A name in parentheses and its bounds after them, `FVector4f(Transform)[3]`: an array, as `FVector4f Transform[3]`
      // (Unreal's StaticMeshResources.h, a parameter of SetInstanceTransformInternal; until 2026-12-20 "expected ')' after
      // parameters (at '(')").
      if (int after = parenthesizedNameThenBounds(0);
          after && (at(P::Comma, after) || at(P::RParen, after) || at(P::Assign, after) || at(P::Semi, after)))
      {
        advance(); // (
        parseQualifiedName(d.name, true);
        advance(); // )
        d.type = parseArraySuffixes(d.type);
        return;
      }
      // Function pointer / reference-to-array: ( * name )(params) or ( & name )[N]
      if (at(P::LParen) && (((at(P::Star, 1) || at(P::Amp, 1) || at(P::AndAnd, 1)) &&
                             (atIdent(2) || at(P::ColonColon, 2) || at(Kw::const_, 2) || at(Kw::volatile_, 2) || at(P::Star, 2) ||
                              at(P::Amp, 2) || at(P::AndAnd, 2) || at(P::LParen, 2) || at(P::Ellipsis, 2))) ||
                            memberPointerAhead(1) > 0 || (at(P::LParen, 1) && parenthesisedDeclaratorAhead(0, true))))
      {
        parseParenthesizedDeclarator(d, scope);
        return;
      }
      // Structured binding: auto [a, b] = ..., also auto& [a, b] and const auto& [a, b]
      if (at(P::LBracket) && autoUnderRefs(d.type))
      {
        advance();
        std::vector<Expr*> names;
        while (atIdent())
        {
          NameExpr* n = node<NameExpr>(pos);
          NamePart part;
          part.symbol = tok().id;
          advance();
          n->name.parts = makeSpanOf(std::vector<NamePart>{part});
          names.push_back(n);
          if (!accept(P::Comma))
            break;
        }
        expect(P::RBracket, "expected ']'");
        d.structuredBindings = makeSpanOf(names);
        return;
      }
      // A name in capitals between the type and the declared name, which C++ writes for a macro of specifier words or of
      // nothing (`int FORCE_INLINE f()`, `T* RESTRICT p`), is passed over in the C++ the converter reads. kpp has no
      // macros (design.md 7): there it is an error, not a name the declaration leaves out (`i32 FOO_BAR x = 1;` declared
      // x, without a word).
      if (atMacroName() && (atIdent(1) || at(P::ColonColon, 1)) && !at(P::ColonColon, 1))
      {
        macroUseInKpp(pos, "kpp has no macros (design.md 7): a name between a declaration's type and its name is no specifier");
        advance();
      }
      if (atIdent() || at(P::ColonColon) || at(P::Tilde) || at(Kw::operator_))
      {
        if (!parseQualifiedName(d.name, true))
        {
          error("expected declarator name");
          return;
        }
      }
      skipAttributes();
      // (and a macro of specifier words of the C++ the converter reads where an attribute stands after the name: Cycles'
      // `Ray ray ccl_optional_struct_init;`, a macro of nothing, ParsedFile::specifierMacros; until 2026-12-08 the parse
      // lost there)
      while (!d.name.empty() && atSpecifierMacro())
      {
        skipSpecifierMacro();
        skipAttributes();
      }
      if (at(P::LBracket) && !at(P::LBracket, 1))
      {
        d.type = parseArraySuffixes(d.type);
        // Attributes after the bounds are the declarator's, as after its name: `long mc_fpstate[64]
        // __attribute__((__aligned__(16)))` (FreeBSD's machine/ucontext.h), a member's alignment (pushDecl), and
        // stb_image's `short data[64] __attribute__((aligned(16)))` (its STBI_SIMD_ALIGN for GCC and clang) in the C
        // the converter reads and in kpp code, a local's (until 2026-12-01 an imported header's alone).
        skipAttributes();
      }
      if (at(P::LParen) && !d.name.empty())
      {
        // Function, unless this is a variable with parenthesised initializer. Decide by looking
        // at the contents: a parameter list starts with a type or is empty. A parameter's own
        // declarator has no such initializer: `void call(void callback(i32))` declares a parameter
        // of a function type, a pointer to the function ([dcl.fct] 5; until 2026-12-01 "expected ')'
        // after parameters" in kpp, whose `T x(...)` in a body is a variable).
        if (&d == parameterDeclarator || looksLikeParameterList(scope))
        {
          if (scope == Scope::Namespace && dialect == Dialect::Cpp) // (in kpp it is a function: design.md 22)
            d.objectArgs = bareNameArguments();
          d.isFunction = true;
          parseFunctionSuffix(d);
        }
      }
      if (at(P::Colon) && !at(P::ColonColon) && scope == Scope::Class && !d.isFunction)
      {
        advance();
        d.bitfield = parseConditionalExpression();
        // (GCC's attributes after the width are the declarator's, as those after a name are: abseil's `bool modified_ : 1
        // __attribute__((guarded_by(mutex)));`)
        if (atIdent() && spelling() == "__attribute__")
          skipAttributes();
      }
    }

    Type* parseArraySuffix(Type* element)
    {
      ArrayType* a = node<ArrayType>(pos);
      advance();
      a->element = element;
      a->size = at(P::RBracket) ? nullptr : parseExpression();
      expect(P::RBracket, "expected ']'");
      return a;
    }

    // Every `[N]` after a declarator: `int a[2][3]` is an array of 2 arrays of 3 ints, so the
    // last suffix is the innermost type.
    Type* parseArraySuffixes(Type* element)
    {
      std::vector<ArrayType*> suffixes;
      while (at(P::LBracket))
        suffixes.push_back(static_cast<ArrayType*>(parseArraySuffix(nullptr)));
      Type* result = element;
      for (size_t i = suffixes.size(); i-- > 0;)
      {
        suffixes[i]->element = result;
        result = suffixes[i];
      }
      return result;
    }

    // The tokens from `from` to `to` (the `)` a type's reading stopped at) read again as an expression, when that is a
    // subscript (`view[0]`) and the reading took them all, else none: sizeof's operand, which the walk decides between
    // (the parser does not know whether the name is a type). Its diagnostics and token splits are undone; the parser
    // ends at `to`.
    Expr* indexReading(uint32_t from, uint32_t to)
    {
      size_t savedDiagnostics = out.diagnostics.size();
      size_t mark = scratch.size();
      bool savedRecovery = inRecovery;
      restore(from);
      Expr* index = parseExpression();
      bool whole = !inRecovery && pos == to && index && index->kind == NodeKind::IndexExpr && splitsFrom(from).empty();
      inRecovery = savedRecovery;
      out.diagnostics.resize(savedDiagnostics);
      scratch.resize(mark);
      restore(from);
      restore(to);
      return whole ? index : nullptr;
    }

    // At the `(` after a declarator's name, `(a, m);`: only names, then the declaration's end.
    // Without knowing what the names are, a function with unnamed parameters of those types, or an
    // object constructed from those variables; the names as expressions, for the resolver to
    // decide (design.md rule 2), or none.
    Span<Expr*> bareNameArguments()
    {
      // Each a name, qualified or not (`HeavyMode::Disabled`), then `,` or `)`.
      std::vector<std::pair<int, std::vector<NamePart>>> names; // (first token, parts)
      int i = 1;
      for (;;)
      {
        int first = i;
        std::vector<NamePart> parts;
        while (atIdent(i))
        {
          NamePart part;
          part.symbol = tok(i).id;
          parts.push_back(part);
          if (!at(P::ColonColon, i + 1))
            break;
          i += 2;
        }
        if (parts.empty() || !atIdent(i))
          return {};
        names.push_back({first, std::move(parts)});
        if (at(P::Comma, i + 1))
        {
          i += 2;
          continue;
        }
        if (!at(P::RParen, i + 1) || !at(P::Semi, i + 2))
          return {};
        break;
      }
      size_t mark = scratch.size();
      for (auto& [first, parts] : names)
      {
        NameExpr* n = node<NameExpr>(pos + first);
        n->name.parts = makeSpanOf(parts);
        scratch.push_back(n);
      }
      return makeSpan<Expr*>(mark);
    }

    // Whether the argument at token i starts with what no parameter does, a new-expression, an address, `&`, sizeof or
    // alignof, or another prefix operator: a variable's `T x(new U())` (Unreal's VVMSession.cpp `FSession::Session(new
    // FSession());`) and `T x(InPlace, &UObject::execUndefined)` (ScriptCore.cpp's GNatives) were a function's parameters
    // until 2026-12-20, "expected parameter type", and until 2026-12-22 `T x(PF_R32_FLOAT, sizeof(float))` (Niagara's
    // DummyUAVFloat) and `T x(Root, ++TrackID)` (MovieScenePreAnimatedStateTests.cpp). Nor does a macro whose text begins
    // so (ParsedFile::valueMacros): blenlib's `StringRef ref(SUPERSCRIPT_2 SUPERSCRIPT_2);`, two macros of strings, was a
    // function with a parameter of a type and a name until 2026-12-22, and such an object that nothing names went silently.
    bool startsNoParameter(int i) const
    {
      return at(Kw::new_, i) || at(Kw::sizeof_, i) || at(Kw::alignof_, i) || at(P::PlusPlus, i) || at(P::MinusMinus, i) || at(P::Plus, i) ||
             at(P::Minus, i) || at(P::Bang, i) || at(P::Tilde, i) || (at(P::Amp, i) && (atIdent(i + 1) || at(P::ColonColon, i + 1))) ||
             (atIdent(i) && out.isMacroOf(out.valueMacros, spelling(i), tok(i).offset));
    }

    // At token i: a type named by a name (qualified, with template arguments) with no `*` or `&` after it, then a name
    // that a `,`, `)`, `=` or `[` follows: a parameter's type and name, `int32 count` or `TArray<int32> items`. Not a
    // type that kpp's `T^` ends: in C++ `a ^ b` is an exclusive or.
    bool namedTypeAndNameAhead(int i)
    {
      if (!atIdent(i) && !at(P::ColonColon, i))
        return false;
      uint32_t save = pos;
      size_t mark = scratch.size();
      bool savedRecovery = inRecovery;
      size_t savedDiagnostics = out.diagnostics.size();
      size_t savedErrors = allErrors.size();
      uint32_t nodes = out.nodeCount;
      pos += i;
      Type* t = parseType();
      bool result = t && !inRecovery && t->kind == NodeKind::NamedType && !toks[pos - 1].is(P::Caret) && atIdent() &&
                    (at(P::Comma, 1) || at(P::RParen, 1) || at(P::Assign, 1) || (at(P::LBracket, 1) && !at(P::LBracket, 2)));
      restore(save);
      scratch.resize(mark);
      inRecovery = savedRecovery;
      out.diagnostics.resize(savedDiagnostics);
      allErrors.resize(savedErrors);
      out.nodeCount = nodes;
      return result;
    }

    bool looksLikeParameterList(Scope scope)
    {
      // kpp's own sources (design.md 22, the most vexing parse): in a body `T x(...)` is a variable,
      // `T x();` too (value-initialized); at namespace and class scope `T f(...)` is a function, and a
      // variable there is written with `=` or `{}`. A typedef's declarator is a function type when it
      // looks like one, wherever it stands; the converter's C++ input keeps C++'s guesses.
      if (isKpp() && !typedefDeclarators)
        return scope != Scope::Local;
      // (and a named cast, which no parameter starts with: `const TIntPoint<T> TIntPoint<T>::NoneValue(static_cast<T>(INDEX_NONE), ...)`;
      // and a lambda, whose `[` no parameter starts with but its `[[attribute]]`: Unreal's uLangCore, `const CAllocatorInstance
      // GSystemAllocatorInstance([](const CAllocatorInstance *, size_t NumBytes) -> void * { ... }, ...)`, was a function's
      // parameters until 2026-12-02, "expected parameter type (at '[')"; and a brace list: Blender's grease_pencil_add.cc
      // `static std::array<float3, 175> stroke_positions({float3(-1.281f, 0.0f, -0.315f), ...});` was a function's
      // parameters until 2026-12-14, "expected parameter type (at '{')")
      if (at(TokenKind::Number, 1) || at(TokenKind::String, 1) || at(TokenKind::Char, 1) || at(P::Minus, 1) ||
          at(Kw::true_, 1) || at(Kw::false_, 1) || at(Kw::nullptr_, 1) || at(Kw::this_, 1) || at(Kw::static_cast_, 1) ||
          at(Kw::reinterpret_cast_, 1) || at(Kw::const_cast_, 1) || at(Kw::dynamic_cast_, 1) || (at(P::LBracket, 1) && !at(P::LBracket, 2)) ||
          at(P::LBrace, 1) || startsNoParameter(1))
        return false;
      if (scope != Scope::Local) // At namespace/class scope `name(...)` is a function.
        return !laterArgumentIsLiteral() && !firstParameterIsExpression() &&
               !(scope == Scope::Namespace && !isC() && laterArgumentIsCall());
      // A block-scope extern takes no initializer ([dcl.init]; C's constraint too), so its `name(...)` is a function, whatever
      // its parameters' types: strings.cpp's `extern void Win32SetCurrentLocaleName(std::string iso_code);` in OpenTTD's
      // Windows code, which was a variable and "expected ')' (at 'iso_code')".
      if (externDeclarators)
        return true;
      // Local: `T x(args);` is a variable, `T f(int);` a function (rare). Guess: parameter list if
      // empty or starts with a builtin type keyword / const / `void`.
      if (at(P::RParen, 1) || (at(P::Ellipsis, 1) && at(P::RParen, 2))) // (`int16 UObjectTestOverload(...);`, Unreal's SharedPointer.h)
        return true;
      // A first parameter that is a named type and a name, `void OnDisregardForGCSetDisabled(int32 NumObjects);` in a body
      // (Unreal's UObjectArray.cpp), `void f(ns::Q q, ...)`: two names in a row are no expression. Until 2026-12-21 a
      // declaration in a body was a function only where a keyword began its parameters, "expected ')' (at 'NumObjects')".
      if (!isKpp() && namedTypeAndNameAhead(1))
        return true;
      const Token& t = tok(1);
      if (t.getKind() == TokenKind::Keyword && (isBuiltinTypeKeyword(Kw(t.id)) || t.is(Kw::const_)))
        return !at(P::LParen, 2) && !at(P::LBrace, 2) && !at(P::ColonColon, 2) && !at(P::Dot, 2);
      return false;
    }

    // At the `(` after a declarator's name: whether an argument after the first starts with a
    // literal or a brace list, `Box other(HeavyMode::Disabled, 4);`, `Adder added(suite, {"a"});`,
    // which no parameter does. Template argument
    // lists are skipped (`Array<int, 4> a`); a `<` that is a comparison only hides a literal,
    // leaving the list to the other checks.
    bool laterArgumentIsLiteral()
    {
      int depth = 0;
      for (int i = 1;; ++i)
      {
        if (at(TokenKind::End, i))
          return false;
        if (at(P::LParen, i) || at(P::LBracket, i) || at(P::LBrace, i) || at(P::Less, i))
          ++depth;
        else if (at(P::RParen, i) || at(P::RBracket, i) || at(P::RBrace, i) || at(P::Greater, i))
        {
          if (depth == 0)
            return false;
          --depth;
        }
        else if (at(P::Shr, i))
          depth = depth >= 2 ? depth - 2 : 0;
        else if (at(P::Semi, i))
          return false;
        else if (depth == 0 && at(P::Comma, i) &&
                 (at(TokenKind::Number, i + 1) || at(TokenKind::String, i + 1) || at(TokenKind::Char, i + 1) ||
                  at(Kw::true_, i + 1) || at(Kw::false_, i + 1) || at(Kw::nullptr_, i + 1) || at(P::LBrace, i + 1) ||
                  (at(P::LBracket, i + 1) && !at(P::LBracket, i + 2)) || // (a lambda, not a parameter's `[[attribute]]`: `Helper registered(Phase::Ready, []{ ... });`, Unreal's IMPLEMENT_TYPE_LAYOUT)
                  startsNoParameter(i + 1)))
          return true;
      }
    }

    // At the `(` after a declarator's name at namespace scope, in the C++ the converter reads, where the list ends the
    // declaration (a `;` or a `,` after it, no function's body): whether the arguments are names and then a call,
    // `NAME(...)` or `a::NAME(...)` that the `,` or `)` after it ends, which makes the list a variable's initializer (C has
    // no such initializer, and a member's is written with `=` or braces). As parameters, the names would be unnamed
    // parameters' types and the call a parenthesized parameter name or an unnamed function type, which C++ code rarely
    // writes: Blender's text_format_pov.cc `static const Span<const char *> text_format_pov_literals_reserved(
    // text_format_pov_literals_reserved_data, ARRAY_SIZE(text_format_pov_literals_reserved_data));`, a macro the parse
    // leaves unexpanded, was a function's parameters until 2026-12-14, and "expected ')' after parameters". `R (*name)(int)`,
    // `T (&name)[2]` and `R (C::*name)()` stay parameters: a `*`, `&` or `&&` starts what their parentheses hold; so does
    // a list whose first parameter has a name (`void f(Handle h, Result(i32));`).
    bool laterArgumentIsCall()
    {
      int end = afterBalanced(0);
      if (!end || !(at(P::Semi, end) || at(P::Comma, end)))
        return false;
      for (int i = 1; i < end - 1;)
      {
        int k = i;
        if (at(P::ColonColon, k))
          ++k;
        if (!atIdent(k))
          return false;
        while (at(P::ColonColon, k + 1) && atIdent(k + 2))
          k += 2;
        if (at(P::Comma, k + 1))
        {
          i = k + 2;
          continue;
        }
        if (i == 1 || !at(P::LParen, k + 1) || at(P::Star, k + 2) || at(P::Amp, k + 2) || at(P::AndAnd, k + 2) ||
            at(P::RParen, k + 2))
          return false;
        int close = afterBalanced(k + 1);
        return close && (at(P::Comma, close) || close == end - 1);
      }
      return false;
    }

    // At the `(` after a declarator's name: whether what starts inside is an expression, so that
    // `constexpr ID EMPTY(ID(-1));` declares a variable. A parameter is a type followed by a
    // declarator, a default argument, `,` or `)`. `Type(args)` and `Type{args}` are expressions
    // (design.md, kpp v0 rule 2: no most vexing parse, so `Widget w(Size(s));` is a variable),
    // except a parenthesised declarator followed by a parameter list or an array bound
    // (`int (*f)(int)`, `T (&a)[3]`, rule 4).
    bool firstParameterIsExpression()
    {
      uint32_t save = pos;
      size_t mark = scratch.size();
      bool savedRecovery = inRecovery;
      size_t savedDiagnostics = out.diagnostics.size();
      uint32_t nodes = out.nodeCount;
      advance(); // '('
      // (past the macros of specifier words of the C++ the converter reads before the first parameter's type, as its
      // parse passes over them: Cycles' `film_write_pass(ccl_global float *buffer)`, ccl_global a macro of nothing)
      while (atSpecifierMacro())
        skipSpecifierMacro();
      bool expression = at(P::Star) || at(P::Amp) || at(P::LParen) || at(P::Bang) || at(P::Tilde) || at(P::Plus) ||
                        at(P::PlusPlus) || at(P::MinusMinus);
      if (!expression && (atIdent() || at(P::ColonColon) || (at(TokenKind::Keyword) && isBuiltinTypeKeyword(Kw(tok().id)))))
      {
        Type* t = parseType();
        if (!t || inRecovery || at(P::LBrace))
          expression = true;
        else if (int after = parenthesizedNameThenBounds(0); after && (at(P::Comma, after) || at(P::RParen, after) || at(P::Assign, after)))
          expression = false; // `FVector4f(Transform)[3]`: a name in parentheses and its bounds (parseDeclaratorParts)
        else if (at(P::LParen))
        {
          // `R (*name)(...)`, `R (C::*name)(...)`, `R (game::C::*name)(...)`, `R (name)(...)`
          ParenthesizedDeclarator found;
          int end = scanParenthesizedDeclarator(0, found);
          expression = !(end && found.pointer && (at(P::LParen, end) || at(P::LBracket, end))) && !parenthesizedNameThenParameters(0);
        }
        else if (at(P::LBracket) && !at(P::LBracket, 1))
        {
          // An unnamed parameter's bounds end it (`f(Cell[4], i32)`); an expression goes on after them: glog's
          // DEFINE_string writes `static StringFlagDestructor d_vmodule(s_vmodule[0].s, s_vmodule[1].s);` at namespace
          // scope, an object constructed from members of array elements, which was a function's parameters until
          // 2026-12-15, "expected ')' after parameters (at '.')".
          int end = afterBalanced(0);
          while (end && at(P::LBracket, end))
            end = afterBalanced(end);
          expression = end && !(at(P::Comma, end) || at(P::RParen, end) || at(P::Assign, end));
        }
        // A type, a name and an operator: a product, `ThreadGroupSizeX * LoopCountX * 2` (Unreal's PostProcessMobile.cpp,
        // `const FIntPoint FMobileAverageLuminanceCS::TexelsPerThreadGroup(...);`, "expected ')' after parameters" until
        // 2026-12-22)
        else if (atIdent() && (at(P::Star, 1) || at(P::Slash, 1) || at(P::Percent, 1) || at(P::Plus, 1) || at(P::Minus, 1) || at(P::Dot, 1) ||
                               at(P::Arrow, 1) || at(P::Shl, 1) || at(P::Pipe, 1) || at(P::Caret, 1) || at(P::Question, 1)))
          expression = true;
        else
          expression = !(atIdent() || at(P::Star) || at(P::Amp) || at(P::AndAnd) || at(P::Comma) || at(P::RParen) ||
                         at(P::Assign) || at(P::LBracket) || at(P::Ellipsis) || at(Kw::const_) || at(Kw::volatile_));
      }
      restore(save);
      scratch.resize(mark);
      inRecovery = savedRecovery;
      out.diagnostics.resize(savedDiagnostics);
      out.nodeCount = nodes;
      return expression;
    }

    // Parses `(params) cv ref noexcept -> ret override final = 0/default/delete requires ...`.
    void parseFunctionSuffix(Declarator& d)
    {
      expect(P::LParen, "expected '('");
      size_t mark = scratch.size();
      // A parameter's attributes are its own, not the function's: `void set_fatal_handler(void (*handler)(int)
      // __attribute__((noreturn)))` takes a callback that does not return, and returns itself.
      uint16_t functionAttributes = pendingAttributes;
      if (at(Kw::void_) && at(P::RParen, 1))
        advance(); // C's `(void)`: no parameters
      else if (!at(P::RParen))
      {
        for (;;)
        {
          if (accept(P::Ellipsis))
          {
            d.flags |= DF_Variadic;
            break;
          }
          Decl* p = parseParameter();
          if (!p)
            break;
          scratch.push_back(p);
          if (!isKpp() && at(P::Ellipsis) && at(P::RParen, 1)) // (C++'s `int count...`: C's ellipsis without its comma)
          {
            advance();
            d.flags |= DF_Variadic;
          }
          if (!accept(P::Comma))
            break;
        }
      }
      d.params = makeSpan<Decl*>(mark);
      pendingAttributes = functionAttributes;
      if (!expect(P::RParen, "expected ')' after parameters"))
        return;
      for (;;)
      {
        skipAttributes();
        if (accept(Kw::const_)) d.flags |= DF_Const;
        else if (accept(Kw::volatile_)) d.flags |= DF_Volatile;
        else if (accept(P::Amp))
        {
          d.flags |= DF_RefQual;
          d.refQualifier = FunctionDecl::RefQualifier::LValue;
        }
        else if (accept(P::AndAnd))
        {
          d.flags |= DF_RefQual;
          d.refQualifier = FunctionDecl::RefQualifier::RValue;
        }
        else if (at(Kw::noexcept_))
        {
          advance();
          d.flags |= DF_Noexcept;
          if (accept(P::LParen))
          {
            // `noexcept(false)`, `noexcept(isNothrowMoveConstructible<T>)`: noexcept only while the
            // constant is true (FunctionDecl::noexceptCondition), never whatever it says.
            d.noexceptCondition = parseExpression();
            expect(P::RParen, "expected ')' after the noexcept condition");
          }
        }
        else if (at(Kw::throw_) && at(P::LParen, 1))
        {
          advance();
          if (at(P::RParen, 1))
            d.flags |= DF_Noexcept; // `throw()` is `noexcept(true)` (C++17)
          skipBalanced();
        }
        else if (isC() && (at(Kw::asm_) || (atIdent(0) && (spelling() == "__asm" || spelling() == "__asm__"))) && at(P::LParen, 1))
        {
          // A C header's asm label: the symbol the function links as, its string literals joined
          // (`__asm("_" "freopen")`). Until 2026-11-13 the declaration was dropped, the function not declared.
          advance();
          uint32_t open = pos;
          advance();
          std::string label;
          while (at(TokenKind::String))
          {
            std::string_view s = spelling();
            if (s.size() < 2 || s.front() != '"' || s.back() != '"' || s.find('\\') != std::string_view::npos)
              break;
            label += s.substr(1, s.size() - 2);
            advance();
          }
          if (!at(P::RParen) || label.empty())
          {
            error("an asm label is one or more string literals without escapes");
            pos = open;
            skipBalanced();
          }
          else
          {
            advance();
            d.asmLabel = symbols.intern(label);
          }
        }
        else if (atIdent(0) && (spelling() == "override" || spelling() == "final"))
        {
          // (each once, as C++'s virt-specifier-seq has them, [class.mem] 5: until 2026-12-14 `i32 f() override override`
          // passed, as the converter wrote it beside a macro of `override` that it wrote out)
          bool isOverride = spelling() == "override", conditional = isOverride && isKpp() && at(P::LParen, 1);
          uint32_t flag = isOverride ? DF_Override : DF_Final;
          if (d.flags & flag)
            out.diagnostics.push_back({pos, conditional || d.overrideCondition ? "override is written twice: keep one of the two"
                                            : isOverride ? "override is written twice: remove `override`" : "final is written twice: remove `final`"});
          if (conditional)
          {
            // `override(std::isBaseOf<Collector, T>)`: overrides only where the constant is true (FunctionDecl::overrideCondition).
            overrideConditions.push_back(d.overrideToken = pos);
            advance();
            advance();
            d.overrideCondition = parseExpression();
            expect(P::RParen, "expected ')' after the override condition");
          }
          else
            advance();
          d.flags |= flag;
        }
        else if (at(P::Arrow))
        {
          noteRole(pos, FormatTrailingArrow);
          advance();
          d.trailingReturn = parseType();
          if (!d.trailingReturn)
            error("expected trailing return type");
        }
        else if (at(Kw::requires_))
        {
          advance();
          d.requiresClause = parseRequiresClause();
        }
        else if (at(P::Assign) && !d.ofType)
        {
          if (at(TokenKind::Number, 1)) { advance(); advance(); d.flags |= DF_Pure; }
          else if (at(Kw::default_, 1)) { advance(); advance(); d.flags |= DF_Default; }
          else if (at(Kw::delete_, 1)) { advance(); advance(); d.flags |= DF_Delete; }
          else return;
        }
        else if (!isKpp() && atMacroName() && !at(P::LBrace, 1) && !at(P::Semi, 1) && !at(P::Colon, 1))
        {
          // e.g. `void f() KPP_NORETURN;` (C++ alone: in kpp, `F(x) F(x);` is two calls, the first without its ';')
          advance();
          if (at(P::LParen))
            skipBalanced();
        }
        else if (!isKpp() && atMacroName() && (at(P::LBrace, 1) || at(P::Semi, 1) || at(P::Colon, 1)))
        {
          advance();
        }
        else
          return;
      }
    }

    Decl* parseParameter()
    {
      // (its own attributes, not its function's, nor an earlier parameter's: `[[maybe_unused]] int x`; its alignment and GCC's
      // attributes too: `void (*cb)(int x __attribute__((aligned(16))))` aligns no cb)
      const MarksOfItsOwn marks(*this);
      uint32_t start = pos;
      skipAttributes();
      uint32_t flags = 0;
      parseDeclSpecifiers(flags);
      ParamDecl* p = decl<ParamDecl>(start);
      p->type = parseType(true, &p->isPack);
      if (!p->type)
      {
        // `constexpr Pair<int, int> t(100, 200);` at namespace or class scope: a function there
        // (design.md 22), whose parameter list holds a value: say how a variable is written.
        if (isKpp() && (at(TokenKind::Number) || at(TokenKind::String) || at(TokenKind::Char) || at(Kw::true_) || at(Kw::false_) ||
                        at(Kw::nullptr_) || at(P::Minus) || at(P::Amp) || at(P::LBrace)))
          error("expected parameter type: at namespace and class scope `T name(...)` declares a function; write a variable `T name{...}` or "
                "`T name = T(...)` (design.md 22)");
        else
          error("expected parameter type");
        return nullptr;
      }
      if (accept(P::Ellipsis))
        p->isPack = true;
      Declarator d;
      d.type = p->type;
      d.ofParameter = true;
      {
        Restore<const Declarator*> restoreParameter(parameterDeclarator);
        parameterDeclarator = &d;
        parseDeclarator(d, Scope::Local);
      }
      p->type = d.type;
      p->isPack = p->isPack || d.isPack;
      p->nameInParentheses = d.nameInParentheses;
      p->attributes |= pendingAttributes & ATTR_MaybeUnused;
      if (!d.name.empty())
        p->name = d.name.last().symbol;
      if (d.isFunction)
      {
        functionTypeOfDeclarator(d, start);
        p->type = d.type;
      }
      if (accept(P::Assign))
      {
        if (atIdent(kwCaller) && (at(P::Comma, 1) || at(P::RParen, 1)))
        {
          noteWord(pos);
          p->defaultValue = node<CallerExpr>(pos); // the compiler fills in the call site
          advance();
        }
        else
        {
          bool outer = inDefaultArgument;
          inDefaultArgument = true; // (`caller.line()` in it: the call site's line)
          p->defaultValue = parseAssignment();
          inDefaultArgument = outer;
        }
      }
      else if (at(P::LBrace))
        p->defaultValue = parseBraceInit();
      return p;
    }

    // A function declarator that declares no function (a parameter `int f(int)`, a typedef's
    // name): its type becomes the function type, and it is a declarator of that type.
    void functionTypeOfDeclarator(Declarator& d, uint32_t start)
    {
      FunctionType* f = node<FunctionType>(start);
      f->result = d.type;
      f->params = d.params;
      f->isVariadic = (d.flags & DF_Variadic) != 0;
      f->isNoexcept = (d.flags & DF_Noexcept) != 0;
      f->noexceptCondition = d.noexceptCondition;
      f->isVolatile = (d.flags & DF_Volatile) != 0;
      f->isConst = (d.flags & DF_Const) != 0;
      f->refQualifier = uint8_t(d.refQualifier);
      d.type = f;
      d.flags &= ~DF_Variadic;
      d.isFunction = false;
    }

    Expr* bothClauses(Expr* first, Expr* second)
    {
      BinaryExpr* both = node<BinaryExpr>(first->token);
      both->lhs = first;
      both->rhs = second;
      both->op = uint32_t(P::AndAnd);
      both->isKeyword = false;
      return both;
    }

    void finishFunction(uint32_t start, Type* returnType, Declarator& d, uint32_t flags, TemplateHeader templ, Scope scope)
    {
      FunctionDecl* f = decl<FunctionDecl>(start);
      f->returnType = returnType;
      f->name = d.name;
      f->params = d.params;
      f->objectArgs = d.objectArgs;
      bool defaulted = false, split = false;
      for (Decl* p : d.params)
      {
        p->parent = f; // Parameters belong to the function (its template parameters are in scope for them).
        auto* param = static_cast<ParamDecl*>(p);
        split = split || (defaulted && !param->defaultValue && !param->isPack) || (param->defaultValue && d.name.parts.size() > 1);
        defaulted = defaulted || param->defaultValue;
      }
      // And so do the functions of the lambdas in its signature, a default argument's among them.
      adoptLambdaFunctions(start, f);
      if (split)
        out.splitDefaults.push_back(f);
      f->flags |= flags | d.flags;
      f->trailingReturn = d.trailingReturn;
      f->requiresClause = d.requiresClause ? d.requiresClause : templ.requiresClause;
      if (d.requiresClause && templ.requiresClause)
      {
        // A requires clause after the template's parameters and one after the declarator are both the function's
        // constraint, their conjunction ([temp.constr.decl] 3). Until 2026-12-15 the second alone was kept: a call whose
        // arguments the first refused took the function, silently (`template<class T> requires (sizeof(T) > 4) i32 g(T)
        // requires true` was g(1)'s, where C++ takes another overload of g).
        f->requiresClause = bothClauses(templ.requiresClause, d.requiresClause);
      }
      // (the header of a member of a plain class or of a namespace, `template<i32 N> requires (N == 1) i32 Plain::f()`, is its own)
      if (templ.requiresClause && !templ.nested && f->name.parts.size() > 1 &&
          std::any_of(f->name.parts.begin(), f->name.parts.end() - 1, [](const NamePart& part) { return part.hasTemplateArgs; }))
        f->classRequires = d.requiresClause ? 2 : 1;
      adoptRequiresParams(f->requiresClause, f);
      f->condition = pendingCondition;
      pendingCondition = nullptr;
      f->explicitCondition = pendingExplicitCondition;
      pendingExplicitCondition = nullptr;
      f->conversionMark = pendingConversionMark;
      pendingConversionMark = UINT32_MAX;
      f->noexceptCondition = d.noexceptCondition;
      f->refQualifier = d.refQualifier;
      f->asmLabel = d.asmLabel;
      if (pendingAttributes & ATTR_NoUniqueAddress)
        error("[[no_unique_address]] is for a data member that is no bit field");
      f->attributes = pendingAttributes;
      noteDeprecation(f);
      pendingAttributes = 0;
      f->target = std::exchange(pendingGnuTarget, UINT32_MAX);
      f->returnsTwice = std::exchange(pendingGnuReturnsTwice, false);
      f->constructorAttribute = std::exchange(pendingGnuConstructor, false);
      f->weak = std::exchange(pendingGnuWeak, false) || d.gnuWeak;
      setTemplateParams(f, templ.params);
      f->isTemplate = templ.present;
      // `void f(const auto& x)`, `int get(lua_State* L, auto PrototypeT::*... members)`: an
      // abbreviated function template, its `auto`s invented parameters after the written ones.
      std::vector<Decl*> invented(templ.params.begin(), templ.params.end());
      if (inventAutoParams(f->params, invented))
      {
        setTemplateParams(f, makeSpanOf(invented));
        f->isTemplate = true;
      }
      const NamePart& last = d.name.last();
      // A friend declaration of another class's constructor, destructor or conversion function (`friend
      // Minimal::Minimal(const Name&);`) names that class's member and declares none of the class it is in (until
      // 2026-11-29 it was taken for one: Unreal's FName had FMinimalName's constructor for its copy constructor).
      const bool member = !(f->flags & DF_Friend);
      if (last.special == 1) f->flags |= member ? DF_Destructor : 0;
      else if (last.special == 2) f->flags |= DF_Operator;
      else if (last.special == 3) f->flags |= member ? DF_Conversion : 0;
      else if (!returnType && member) f->flags |= DF_Constructor;
      if (d.overrideCondition)
      {
        if (scope == Scope::Class && f->name.parts.size() == 1 && !f->isTemplate &&
            !(f->flags & (DF_Static | DF_Friend | DF_Constructor | DF_Destructor)))
        {
          f->overrideCondition = d.overrideCondition;
          std::erase(overrideConditions, d.overrideToken);
        }
        else
          f->flags &= ~uint32_t(DF_Override); // (an error at its `override`, said once)
      }
      bool functionTry = accept(Kw::try_);
      // Constructor initializers.
      if (at(P::Colon))
      {
        advance();
        // Part of the function's body ([dcl.fct.def.general] 1): a closure made there is the function's, as one of its
        // block's is (its parent, and so an instance's copy of it: the elements of a pack it captures, `[&args...]` of
        // `TStaticArray(EInPlace, ArgTypes&&... Args) : TStaticArray{..., [&Args...](uint32) {...}}`).
        Decl* initsParent = currentParent;
        currentParent = f;
        std::vector<FunctionDecl::CtorInit> inits;
        for (;;)
        {
          FunctionDecl::CtorInit init{};
          if (!parseQualifiedName(init.member, true, false))
          {
            error("expected member initializer");
            break;
          }
          size_t mark = scratch.size();
          if (accept(P::LParen))
          {
            parseExpressionList(P::RParen);
            init.braced = false;
            expect(P::RParen, "expected ')'");
          }
          else if (at(P::LBrace) && at(P::Dot, 1) && atIdent(2))
          {
            // `either{.ansi = literal}`, designators (Unreal's NameTypes.h): the braced list the member is
            // made from, its one argument (designated; `either{{.ansi = literal}}`'s list is the member's argument)
            scratch.push_back(parseBraceInit());
            init.braced = true;
            init.designated = true;
          }
          else if (accept(P::LBrace))
          {
            parseExpressionList(P::RBrace);
            init.braced = true;
            expect(P::RBrace, "expected '}'");
          }
          else
          {
            error("expected '(' or '{' in member initializer");
            break;
          }
          init.args = makeSpan<Expr*>(mark);
          init.isPack = accept(P::Ellipsis);
          inits.push_back(init);
          if (!accept(P::Comma))
            break;
        }
        f->ctorInits = makeSpanOf(inits);
        currentParent = initsParent;
      }
      if (functionTry || at(Kw::try_))
      {
        // A function-try-block, `int f() try { ... } catch (int e) { ... }`: the body is the try
        // statement, its handlers kept (until 2026-11-05 they were skipped, and what they caught
        // left the function). A constructor's (GameView's) also takes what its member initializers
        // throw, after the subobjects made are destroyed (codegen runs them inside the try), and
        // its handlers rethrow at their end, as C++ has it. A destructor's is not done yet.
        uint32_t tryStart = pos;
        accept(Kw::try_);
        if (inTest)
          f->testCode = 1; // (no frame: a line less, never a wrong one)
        if (f->flags & DF_Destructor)
          error("a function-try-block of a destructor is not supported yet");
        const bool numbers = !numberingFunction && !insideFunction(); // (one at file or class level; a local class's member counts in its)
        if (numbers)
          beginNumbering(f, tryStart);
        Decl* savedParent = currentParent;
        currentParent = f;
        TryStmt* s = node<TryStmt>(tryStart);
        s->body = parseBlock();
        s->handlers = parseHandlers();
        if (f->flags & DF_Constructor)
        {
          s->constructorTry = true;
          std::vector<TryStmt::Handler> handlers(s->handlers.begin(), s->handlers.end());
          for (TryStmt::Handler& h : handlers)
          {
            ThrowExpr* rethrow = node<ThrowExpr>(h.body->token);
            rethrow->operand = nullptr;
            ExprStmt* last = node<ExprStmt>(h.body->token);
            last->expr = rethrow;
            BlockStmt* body = node<BlockStmt>(h.body->token);
            body->stmts = makeSpanOf(std::vector<Stmt*>{h.body, last});
            h.body = body;
          }
          s->handlers = makeSpanOf(handlers);
        }
        BlockStmt* body = node<BlockStmt>(tryStart);
        body->stmts = makeSpanOf(std::vector<Stmt*>{s});
        f->body = body;
        currentParent = savedParent;
        if (numbers)
          numberingFunction = nullptr;
        ++out.functionBodies;
      }
      else if (at(P::LBrace))
      {
        const bool numbers = !numberingFunction && !insideFunction(); // (one at file or class level; a local class's member counts in its)
        if (numbers)
          beginNumbering(f, pos);
        Decl* savedParent = currentParent;
        currentParent = f;
        if (!roles && (f->attributes & ATTR_Startup))
          f->testCode = 1; // (a test's registration, which the parser wrote: test code, no test frame)
        else if (!roles && (inTest || testBodies.count(pos)))
          markTestFunction(f);
        f->body = parseBlock();
        currentParent = savedParent;
        if (numbers)
          numberingFunction = nullptr;
        ++out.functionBodies;
      }
      else if (!expect(P::Semi, "expected ';' or function body"))
        return;
      else if (inTest)
        f->testCode = 1; // (a declaration: the resolver's checkTestDeclaration compares it with the body)
      if (f->constructorAttribute && (!f->body || !f->params.empty() || f->isTemplate || (currentParent && currentParent->kind == NodeKind::ClassDecl)))
        errorAt(f->token, "GCC's constructor attribute, which makes a function run at startup, goes on the definition of a function without parameters "
                          "that is no template's or class's");
      pushDecl(f);
    }

    // At a literal's own suffix (`1.5_km`): an identifier starting with '_' right after the literal
    // token before it, no space between (the lexer splits it off).
    bool userSuffixAhead() const
    {
      if (!atIdent() || pos == 0 || spelling().empty() || spelling()[0] != '_')
        return false;
      const Token& before = toks[pos - 1];
      return (before.getKind() == TokenKind::Number || before.getKind() == TokenKind::String || before.getKind() == TokenKind::Char) &&
             before.offset + before.length == tok().offset;
    }

    // A user-defined literal, `1.5_km`, `'x'_c`, `"text"_s`: the call of the literal operator
    // operator""_km with the literal (C++'s [lex.ext]: a number as itself, a string with its length
    // after it, sizeof(s) / sizeof(*s) - 1 written with no literal of its own). Without a suffix, l.
    Expr* userLiteral(LiteralExpr* l, uint32_t start)
    {
      if (!userSuffixAhead())
        return l;
      uint32_t suffix = pos;
      NameExpr* callee = node<NameExpr>(suffix);
      NamePart part;
      part.symbol = symbols.intern("operator\"\"" + std::string(spelling()));
      // A string literal's call is `operator""_x<"abc">()` where the name finds a string literal operator template, as a
      // lookup tells (C++20 [lex.ext] 5, GlobalScope::Impl::chooseLiteralForm): the name has that form's template argument,
      // the literal (a node of its own), which no count shows until that form is chosen.
      bool forms = l->literalKind == TokenKind::String && isKpp();
      if (forms)
      {
        LiteralExpr* argument = node<LiteralExpr>(start);
        argument->literalKind = TokenKind::String;
        argument->keyword = Kw::Count;
        part.templateArgs = makeSpanOf(std::vector<Node*>{argument});
        part.templateArgs.count = 0;
      }
      callee->name.parts = makeSpanOf(std::vector<NamePart>{part});
      advance();
      Expr* call = literalOperatorCall(l, start, callee);
      if (forms)
        static_cast<CallExpr*>(call)->literalForms = 1;
      return call;
    }

    // A string literal with the standard library's suffix, `"text"sv` (a std::StringView) or `"text"s` (a std::String;
    // `L"text"s` a std::WString): the call of std::operator""sv or std::operator""s with the literal and its length, as
    // C++'s, which a kpp program has with no `using namespace std::literals` (kpp has no using-directive for std). Any
    // other suffix not starting with '_' is an error, as in C++, where no literal operator has it. Until 2026-12-01 the
    // suffix was dropped and the literal was its chars' array, silently: `f("abc"sv)` called f(const char*) over
    // f(std::StringView), `chars == "abc"s` compared addresses, "a\0b"sv was one char long. In C++ (the converter's
    // input) the literal stays as it is: the converter writes it unchanged.
    Expr* standardLiteral(LiteralExpr* l, uint32_t start)
    {
      if (!isKpp())
        return userLiteral(l, start);
      std::string_view suffix;
      uint32_t at = start;
      for (uint32_t i = start; i < pos; ++i)
        if (toks[i].getKind() == TokenKind::String)
          if (std::string_view written = literalSuffix(toks[i]); !written.empty())
          {
            // (`"a"sv "b"sv` is one literal with that suffix; two suffixes, C++ refuses too)
            if (!suffix.empty() && written != suffix)
            {
              errorAt(i, "two suffixes in one string literal (its pieces concatenate)");
              return l;
            }
            suffix = written;
            at = i;
          }
      // (a raw string's suffix is a token of its own, `R"(text)"sv`: an identifier right after it, no space between)
      if (suffix.empty() && atIdent() && !spelling().starts_with("_") && toks[pos - 1].getKind() == TokenKind::String &&
          toks[pos - 1].offset + toks[pos - 1].length == tok().offset)
      {
        suffix = spelling();
        at = pos;
        advance();
      }
      if (suffix.empty())
        return userLiteral(l, start);
      if (suffix != "s" && suffix != "sv")
      {
        errorAt(at, keptMessage("the suffix " + std::string(suffix) + " of a string literal is no suffix kpp has: the standard library's "
                                "are s (a std::String) and sv (a std::StringView), and a program's own starts with '_' "
                                "(operator\"\"_" + std::string(suffix) + ")"));
        return l;
      }
      NameExpr* callee = node<NameExpr>(start);
      NamePart part;
      part.symbol = symbols.intern("operator\"\"" + std::string(suffix));
      callee->name.parts = libraryNameParts(part);
      callee->name.global = true;
      return literalOperatorCall(l, start, callee);
    }

    // The call of a literal operator with the literal (C++'s [lex.ext]: a number as itself, a string with its length after
    // it, sizeof(s) / sizeof(*s) - 1 written with no literal of its own).
    Expr* literalOperatorCall(LiteralExpr* l, uint32_t start, NameExpr* callee)
    {
      CallExpr* call = node<CallExpr>(start);
      call->callee = callee;
      std::vector<Expr*> args{l};
      if (l->literalKind == TokenKind::Number)
      {
        // An integer as unsigned long long, a floating literal as long double (the operator's
        // parameter C++ chooses by the literal's kind, never by overload ranking of its type).
        std::string_view text = spelling(toks[start]);
        bool hex = text.size() > 1 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X');
        bool floating = text.find('.') != std::string_view::npos ||
                        (hex ? text.find_first_of("pP") != std::string_view::npos : text.find_first_of("eE") != std::string_view::npos);
        BuiltinType* t = node<BuiltinType>(start);
        t->keyword = floating ? Kw::double_ : Kw::int_;
        t->longCount = floating ? 1 : 2;
        t->isUnsigned = !floating;
        CastExpr* asParameter = node<CastExpr>(start);
        asParameter->type = t;
        asParameter->operand = l;
        args[0] = asParameter;
      }
      if (l->literalKind == TokenKind::String)
      {
        auto literal = [&]
        {
          LiteralExpr* s = node<LiteralExpr>(start);
          s->literalKind = TokenKind::String;
          s->keyword = Kw::Count;
          return s;
        };
        auto size = [&](bool element)
        {
          SizeofExpr* z = node<SizeofExpr>(start);
          z->sizeofKind = Kw::sizeof_;
          if (element)
          {
            UnaryExpr* first = node<UnaryExpr>(start);
            first->operand = literal();
            first->op = uint32_t(P::Star);
            first->isKeyword = false;
            first->postfix = false;
            z->operand = first;
          }
          else
            z->operand = literal();
          return z;
        };
        auto binary = [&](P op, Expr* a, Expr* b)
        {
          BinaryExpr* e = node<BinaryExpr>(start);
          e->lhs = a;
          e->rhs = b;
          e->op = uint32_t(op);
          e->isKeyword = false;
          return e;
        };
        args.push_back(binary(P::Minus, binary(P::Slash, size(false), size(true)), binary(P::Slash, size(true), size(true))));
      }
      call->args = makeSpanOf(args);
      return call;
    }

    // A try statement's (or function-try-block's) handlers: `catch (T name) { ... }`, `catch (...)`.
    Span<TryStmt::Handler> parseHandlers()
    {
      std::vector<TryStmt::Handler> handlers;
      while (at(Kw::catch_))
      {
        advance();
        TryStmt::Handler h{};
        expect(P::LParen, "expected '(' after catch");
        if (!accept(P::Ellipsis))
          h.param = parseParameter();
        expect(P::RParen, "expected ')'");
        LocalNamesMark handlerNames(*this);
        declareLocal(h.param);
        h.body = parseBlock();
        handlers.push_back(h);
      }
      return makeSpanOf(handlers);
    }

    void parseInitializer(VariableDecl* v)
    {
      // (a typedef has no initializer, as in C++: `typedef i32 F(i32(x));`, whose parameter `i32(x)` C++ reads as `i32 x`,
      // and kpp as a value (design.md 22): its parentheses dropped, F was i32, silently. In kpp alone:
      // the converter's C++ may have a macro there, `typedef void (VKAPI_PTR* F)(i32);`, and what it writes is checked here)
      if (isKpp() && (v->flags & DF_Typedef) && (at(P::Assign) || at(P::LBrace) || at(P::LParen)))
        errorAt(pos, at(P::LParen) ? "a typedef takes no initializer: what its parentheses hold reads as a value here, not as parameters (a parameter's "
                                     "name takes no parentheses: `typedef i32 F(i32 x);`)"
                                   : "a typedef takes no initializer");
      if (accept(P::Assign))
      {
        v->init = at(P::LBrace) ? parseBraceInit() : parseAssignment();
      }
      else if (at(P::LBrace))
      {
        BraceInitExpr* list = parseBraceInit();
        list->direct = true;
        v->init = list;
        v->bracedInit = true;
      }
      else if (at(P::LParen))
      {
        // Direct initialization `T x(args)`.
        uint32_t start = pos;
        advance();
        FunctionalCastExpr* c = node<FunctionalCastExpr>(start);
        c->type = v->type;
        c->braced = false;
        size_t mark = scratch.size();
        parseExpressionList(P::RParen);
        c->args = makeSpan<Expr*>(mark);
        expect(P::RParen, "expected ')'");
        v->init = c;
      }
    }

    // --- namespaces, using, templates ---

    // inlineSpecifier: `inline namespace V2 {`, whose `inline` the declaration's specifiers read
    // (until 2026-11-05 dropped: the namespace was no inline one, its names not the enclosing's).
    void parseNamespace(bool inlineSpecifier = false)
    {
      uint32_t start = pos;
      advance();
      NamespaceDecl* ns = decl<NamespaceDecl>(start);
      ns->isInline = inlineSpecifier;
      if (at(Kw::inline_))
      {
        advance();
        ns->isInline = true;
      }
      skipAttributes();
      if (atIdent())
      {
        if (at(P::Assign, 1))
        {
          // namespace alias
          UsingAliasDecl* alias = decl<UsingAliasDecl>(start);
          alias->name = tok().id;
          advance();
          advance();
          NamedType* n = node<NamedType>(pos);
          if (!parseQualifiedName(n->name, true, false))
            error("expected namespace name");
          alias->type = n;
          expect(P::Semi, "expected ';'");
          pushDecl(alias);
          return;
        }
        parseQualifiedName(ns->nested, false, false);
        ns->name = ns->nested.parts[0].symbol;
      }
      if (!expect(P::LBrace, "expected '{' after namespace"))
        return;
      Decl* savedParent = currentParent;
      Access savedAccess = currentAccess;
      currentParent = ns;
      currentAccess = Access::Default;
      size_t mark = scratch.size();
      while (!at(P::RBrace) && !at(TokenKind::End))
        parseDeclaration(Scope::Namespace);
      ns->decls = makeSpan<Decl*>(mark);
      currentParent = savedParent;
      currentAccess = savedAccess;
      expect(P::RBrace, "expected '}' to close namespace");
      pushDecl(ns);
    }

    // An explicit type (design.md 33), from `explicit` on: an enum class of that underlying type with no values of its own
    // (`explicit bool`'s are False and True). `using X = explicit T;` has none but the str() the parser writes; `class X :
    // explicit T { members };` (kovarex, 2026-11-23, SurfaceIndex) has the members a kpp enum may have, `this` the value,
    // all public (`public:` may stand among them; `private:` and `protected:` are errors: the value has no private part).
    void parseExplicitType(uint32_t start, uint32_t name, uint16_t attributes, bool body)
    {
      EnumDecl* e = decl<EnumDecl>(start);
      NamePart part;
      part.symbol = name;
      e->name.parts = makeSpanOf(std::vector<NamePart>{part});
      e->isClass = true;
      e->isDefinition = true;
      e->isExplicitType = true;
      e->attributes = attributes;
      numberType(e, false);
      advance();
      e->underlying = parseType();
      if (!e->underlying)
      {
        error("expected the explicit type's underlying type");
        return;
      }
      if (e->underlying->kind == NodeKind::BuiltinType && static_cast<BuiltinType*>(e->underlying)->keyword == Kw::bool_)
      {
        Decl* savedParent = currentParent;
        currentParent = e;
        std::vector<Decl*> values;
        for (const char* valueName : {"False", "True"})
        {
          EnumeratorDecl* en = decl<EnumeratorDecl>(start);
          en->name = symbols.intern(valueName);
          values.push_back(en);
        }
        currentParent = savedParent;
        e->enumerators = makeSpanOf(values);
      }
      Decl* savedParent = currentParent;
      currentParent = e;
      size_t mark = scratch.size();
      ++enumBodies;
      bool closed = false;
      if (body)
      {
        if (expect(P::LBrace, "expected '{' after the explicit type's underlying type"))
        {
          while (!at(P::RBrace) && !at(TokenKind::End))
          {
            if (accept(P::Semi))
              continue;
            if (at(Kw::public_) && at(P::Colon, 1))
            {
              advance();
              advance();
              continue;
            }
            if ((at(Kw::private_) || at(Kw::protected_)) && at(P::Colon, 1))
            {
              error("an explicit type's members are all public: its value is the underlying type's, with no private part (design.md 33)");
              advance();
              advance();
              continue;
            }
            // (an enum's friends are no hidden friends a call finds, kpp's lookup has them for classes only: an error here, not
            // at each use)
            if (at(Kw::friend_) || (at(Kw::constexpr_) && at(Kw::friend_, 1)))
              error("a friend function in an explicit type is not supported yet: declare the operator a member, or rely on an implicit conversion operator (design.md 33)");
            parseDeclaration(Scope::Enum);
            if (inRecovery)
              break;
          }
          closed = at(P::RBrace);
        }
      }
      // Its text is its value's (design.md 33; the library's appendTo writes the underlying value), and str() is that
      // text, as appendTo makes str() of other types: `index.str()` is "9", an explicit bool's "true". One the type
      // declares replaces it. (`using X = explicit T;`'s is written after the declaration's `;`, so its own tokens stay
      // the declaration's: hover shows them.)
      bool written = body ? closed : expect(P::Semi, "expected ';'");
      if (written && !declaresMember(mark, kwStr))
      {
        std::vector<Token> made = synthesize("std::String str() const { return std::toString(this); }", body ? pos : pos - 1);
        toks.insert(toks.begin() + pos, made.begin(), made.end());
        parseDeclaration(Scope::Enum);
      }
      --enumBodies;
      enumDataMembersAreErrors(mark);
      e->members = makeSpan<Decl*>(mark);
      currentParent = savedParent;
      if (body && closed)
      {
        advance();
        expect(P::Semi, "expected ';' after the explicit type");
      }
      pushDecl(e);
    }

    void parseUsing(TemplateHeader templ)
    {
      uint32_t start = pos;
      advance();
      if (accept(Kw::namespace_))
      {
        UsingDirectiveDecl* u = decl<UsingDirectiveDecl>(start);
        if (!parseQualifiedName(u->name, true, false))
          error("expected namespace name");
        expect(P::Semi, "expected ';'");
        pushDecl(u);
        return;
      }
      bool isEnum = accept(Kw::enum_);
      if (isEnum && atIdent() && at(P::Assign, 1)) // (until 2026-12-22 the alias, silently: C++ has no such declaration)
        error("`using enum` names an enumeration that is declared, and an alias is written without `enum`: `using NAME = TYPE;`");
      // (an alias's attributes stand after its name: `using Old [[deprecated("use New")]] = New;`, Unreal's ExternalMutex.h)
      if (atIdent() && (at(P::Assign, 1) || (at(P::LBracket, 1) && at(P::LBracket, 2))))
      {
        UsingAliasDecl* u = decl<UsingAliasDecl>(start);
        u->name = tok().id;
        if (templ.requiresClause)
          errorAt(templ.requiresClause->token, "a requires clause on an alias template is not supported yet (it was dropped until 2026-11-10)");
        setTemplateParams(u, templ.params);
        u->isTemplate = templ.present;
        advance();
        skipAttributes();
        if (!at(P::Assign))
        {
          error("expected '=' in alias");
          return;
        }
        advance();
        skipAttributes();
        // `using ItemStackIndex = explicit u16;`: a type of its own, an enum class of that underlying type with no
        // values of its own (design.md 33): `explicit bool`'s are False and True. Two such aliases of one type are two
        // types (kovarex, 2026-11-22: `explicit`, a keyword already, says what it is; it was `strong` until then).
        if (isKpp() && at(Kw::explicit_))
        {
          if (templ.present)
            error("an explicit type is no template: `template<...> using X = explicit T;` is not supported (design.md 33)");
          parseExplicitType(start, u->name, u->attributes, false);
          return;
        }
        u->type = parseType();
        if (!u->type)
          error("expected type in alias");
        else
          u->type = parseAliasSuffixes(u->type);
        expect(P::Semi, "expected ';'");
        pushDecl(u);
        return;
      }
      for (;;)
      {
        UsingNameDecl* u = decl<UsingNameDecl>(start);
        u->isEnum = isEnum;
        ++usingNames;
        accept(Kw::typename_);
        uint32_t nameToken = pos;
        if (!parseQualifiedName(u->name, true))
        {
          error("expected name after using");
          return;
        }
        // `using setw;`: a using-declaration names a member of a namespace or a class, by what qualifies it, as in C++
        // ([namespace.udecl] 1); one of a bare name names nothing, and its name counted as declared in every file of the
        // program, so that kpp's check passed another file's use of it (glog's converted `using std::setw;`, std having no
        // setw, hid Imath's 20 uses of setw until code generation). `using enum E;` takes a bare name.
        if (!isEnum && !u->name.global && !u->name.typeQualifier && u->name.parts.size() == 1)
        {
          std::string name(u->name.last().symbol == UINT32_MAX ? "" : symbols.name(u->name.last().symbol));
          errorAt(nameToken, keptMessage("`using " + name + ";` names nothing: a using-declaration names a member of a namespace or a "
                                         "class, qualified by it (`using N::" + name + ";`)"));
        }
        u->isPack = accept(P::Ellipsis);
        pushDecl(u);
        if (!accept(P::Comma))
          break;
      }
      expect(P::Semi, "expected ';'");
    }

    // The abstract declarator an alias may put after its type: `T[N]`, `R(Args)`, `R(*)(Args)`
    // (calling conventions are dropped from the tokens before parsing: one convention on x64).
    Type* parseAliasSuffixes(Type* type)
    {
      type = parseTypeSuffixes(type); // pointers, references, (*)(Args), C::*
      if (at(P::LBracket))
        return parseArraySuffixes(type);
      if (at(P::LParen) && !at(P::Star, 1))
      {
        // `using Unary = double(double);`: a function type.
        uint32_t start = pos;
        Declarator d;
        parseFunctionSuffix(d);
        FunctionType* f = node<FunctionType>(start);
        f->result = type;
        f->params = d.params;
        f->isConst = (d.flags & DF_Const) != 0;
        f->isNoexcept = (d.flags & DF_Noexcept) != 0;
        f->noexceptCondition = d.noexceptCondition;
        f->isVolatile = (d.flags & DF_Volatile) != 0;
        f->isConst = (d.flags & DF_Const) != 0;
        f->refQualifier = uint8_t(d.refQualifier);
        f->isVariadic = (d.flags & DF_Variadic) != 0;
        return f;
      }
      return type;
    }

    // The functions of the lambdas written outside any function since the token start (LambdaExpr::ownFunction), beside the
    // declarations of currentParent: use is given each, and they are no one's but its.
    template<typename Use>
    void takeLambdaFunctions(uint32_t start, const Use& use)
    {
      size_t first = lambdaFunctions.size();
      while (first > 0 && lambdaFunctions[first - 1]->token >= start)
        if (FunctionDecl* own = lambdaFunctions[--first]; own->parent == currentParent)
          use(own);
      lambdaFunctions.resize(first);
    }

    // Those since start belong to d, the declaration that they are written in, which has a node once its signature is read: a class
    // that such a lambda's body declares sees d's template parameters (`struct Box { T a; };` in `template<typename T> usize
    // f(std::Function<usize()> g = [] { ... })`, in an alias's type, a noexcept condition), and an instance's copy of d has its own
    // copies of them, its arguments theirs.
    void adoptLambdaFunctions(uint32_t start, Decl* d)
    {
      takeLambdaFunctions(start, [&](FunctionDecl* own)
      {
        if (d->kind == NodeKind::ClassDecl)
          own->templateParams = d->templateParams; // (in its base clause: none of its members is seen there)
        else
          own->parent = d;
      });
    }

    void parseTemplate(Scope scope, uint32_t flags = 0, bool specializationMacro = false)
    {
      const uint32_t start = pos;
      const size_t mark = scratch.size();
      parseTemplated(scope, flags, specializationMacro);
      if (Decl* d = lastPushedDecl(mark))
        adoptLambdaFunctions(start, d);
    }

    void parseTemplated(Scope scope, uint32_t flags, bool specializationMacro)
    {
      uint32_t start = pos;
      advance();
      TemplateHeader header;
      header.present = true;
      header.nested = std::exchange(nestedTemplateHeader, false);
      struct NamesGuard
      {
        ~NamesGuard() { names.resize(mark); }

        std::vector<uint32_t>& names;
        size_t mark;
      } typeNamesGuard{templateTypeNames, templateTypeNames.size()}, valueNamesGuard{templateValueNames, templateValueNames.size()};
      if (specializationMacro)
      {
        // (the macro's `template<>`, a header of no parameters)
      }
      else if (at(P::Less))
      {
        noteRole(pos, FormatTemplateOpen);
        advance();
        size_t mark = scratch.size();
        while (!at(P::Greater) && !at(P::Shr) && !at(TokenKind::End))
        {
          // A macro call that writes a parameter, in the C++ the converter reads (Imath's `template <typename V,
          // IMATH_ENABLE_IF(has_xy<V, T>::value)>`, `enable_if_t<(...), int> = 0`): passed over with its arguments, as
          // the conversion writes its text out in its place; the declaration after the header is read (until 2026-12-19
          // "expected '>' after template parameters", and the parse lost the function, its constructor's `explicit`
          // and its body's members, 47 times in Imath).
          if (dialect == Dialect::Cpp && atMacroName() && at(P::LParen, 1))
          {
            advance();
            skipBalanced();
            if (!accept(P::Comma))
              break;
            continue;
          }
          const uint32_t parameterAt = pos;
          Decl* p = parseTemplateParam();
          if (!p)
            break;
          // A lambda in its default argument sees the parameters before it (`template<typename T, i32 N = [] { struct Box { T a; };
          // return i32(sizeof(Box)); }()>`), which are known where N is not yet.
          if (!lambdaFunctions.empty() && lambdaFunctions.back()->token >= parameterAt)
          {
            std::vector<Decl*> before;
            for (size_t i = mark; i < scratch.size(); ++i)
              before.push_back(static_cast<Decl*>(scratch[i]));
            const Span<Decl*> known = makeSpanOf(before);
            takeLambdaFunctions(parameterAt, [&](FunctionDecl* own) { own->templateParams = known; });
          }
          scratch.push_back(p);
          if (p->kind == NodeKind::TemplateParamDecl)
            if (auto* tp = static_cast<TemplateParamDecl*>(p); tp->valueType && tp->name != UINT32_MAX)
              templateValueNames.push_back(tp->name); // (known in the parameters after it)
          if (!accept(P::Comma))
            break;
        }
        header.params = makeSpan<Decl*>(mark);
        noteRole(pos, FormatTemplateClose);
        if (!acceptTemplateClose())
        {
          error("expected '>' after template parameters");
          return;
        }
      }
      else
      {
        // Explicit instantiation: `template class X<int>;` / `template void f<int>(int);`
        header.present = false;
      }
      // The type parameters are type names while the declaration (and its body) is parsed.
      for (Decl* p : header.params)
        if (p && p->kind == NodeKind::TemplateParamDecl)
          if (auto* tp = static_cast<TemplateParamDecl*>(p); tp->isType && tp->name != UINT32_MAX)
            templateTypeNames.push_back(tp->name);
      if (at(Kw::requires_))
      {
        advance();
        header.requiresClause = parseRequiresClause();
      }
      // A template header makes a template of the class, function, variable, alias or concept declared after it: a
      // namespace after it is none, nor is another header after its specifiers (`template <typename T> constexpr
      // template <typename T> ...`), and until 2026-12-14 the parse passed over the header there, and its specifiers. The
      // converter's removal of fast_float's and glog's forward declarations left such headers, before the next declaration
      // and before `namespace base {` (glog's three `template <>`, of explicit specializations it removed).
      if (at(Kw::namespace_))
        errorAt(start, "a namespace is no template: a template header goes before the class, function, variable, alias or "
                       "concept it makes a template");
      if (at(Kw::template_))
      {
        // Nested template header (member template of a class template).
        size_t mark = scratch.size();
        nestedTemplateHeader = true;
        parseTemplated(scope, flags, false);
        // Attach the outer parameters to the produced declaration.
        if (Decl* d = lastPushedDecl(mark))
        {
          // (only an out-of-class member of a class template takes two headers, the class's and its own: a declaration
          // of one name took the outer header's parameters for its first, so that `template <typename T> template
          // <typename U> U half(U x)` took f64 for the unused T in `half<f64>(3)`, and U was i32, until 2026-12-14)
          const QualifiedName* name = d->kind == NodeKind::FunctionDecl ? &static_cast<FunctionDecl*>(d)->name
                                      : d->kind == NodeKind::VariableDecl ? &static_cast<VariableDecl*>(d)->name
                                      : d->kind == NodeKind::ClassDecl    ? &static_cast<ClassDecl*>(d)->name
                                                                          : nullptr;
          if ((name && !name->empty() && name->parts.size() < 2) || d->kind == NodeKind::UsingAliasDecl)
            errorAt(start, "a template header too many: two are a member of a class template declared outside its class "
                           "(`template <typename T> template <typename U> void Box<T>::put(U value)`), one makes this "
                           "declaration a template");
          if (d->templateParams.empty())
            setTemplateParams(d, header.params);
          else if (!header.params.empty())
          {
            // `template<class S> template<class F> S Frame<S>::merged(F)`: the class's parameters,
            // then the member's, as an out-of-line member of a class template lists them.
            std::vector<Decl*> all(header.params.begin(), header.params.end());
            all.insert(all.end(), d->templateParams.begin(), d->templateParams.end());
            setTemplateParams(d, makeSpanOf(all));
          }
          if (d->kind == NodeKind::FunctionDecl && header.present && header.params.empty())
            ++static_cast<FunctionDecl*>(d)->outerSpecializations;
          // (Its clause is the class's, before the member's own. Until 2026-12-22 it was dropped.)
          if (auto* f = d->kind == NodeKind::FunctionDecl ? static_cast<FunctionDecl*>(d) : nullptr; f && header.requiresClause && !f->classRequires)
          {
            f->classRequires = f->requiresClause ? 2 : 1;
            f->requiresClause = f->requiresClause ? bothClauses(header.requiresClause, f->requiresClause) : header.requiresClause;
            adoptRequiresParams(f->requiresClause, f);
          }
        }
        return;
      }
      uint32_t declFlags = flags;
      uint32_t specifiers = pos;
      parseDeclSpecifiers(declFlags);
      if (pos > specifiers && (at(Kw::template_) || at(Kw::namespace_)))
        errorAt(start, "this template header and its specifiers declare nothing: a template header and the specifiers after "
                       "it go before the class, function, variable, alias or concept they declare, not before another "
                       "template header or a namespace");
      if (!header.present)
      {
        parseExplicitInstantiation(scope, start, flags | declFlags, header);
        return;
      }
      if ((at(Kw::class_) || at(Kw::struct_) || at(Kw::union_)) && parseClassOrElaborated(scope, declFlags, header))
        return;
      if (at(Kw::using_))
      {
        parseUsing(header);
        return;
      }
      if (at(Kw::concept_) || at(Kw::enum_) || true)
      {
        // Everything else: function or variable template, specialisation, friend.
        TemplateHeader h = header;
        if (h.params.empty() && h.present)
          declFlags |= DF_Specialization;
        parseDeclarationInnerWithFlags(scope, h, declFlags);
      }
    }

    // An explicit instantiation ([temp.explicit]), `template` with no parameters after it: `template struct Registry<i32>;`,
    // `template Widget* countsAsButtons<ItemID, f64>(...);`. It declares nothing, as the whole program is compiled together and
    // what is used is instantiated (kept, a function's was a function of its own without a body, which calls chose over the
    // template): what it is parsed as goes, and an ExplicitInstantiationDecl says what it instantiates, for the static data
    // members to build at startup. One that defines something was dropped too, silently, until 2026-12-22: calls of
    // `template i32 twice<i32>(i32 x) { ... }`, a specialization without its `<>`, ran the general twice.
    void parseExplicitInstantiation(Scope scope, uint32_t start, uint32_t flags, const TemplateHeader& header)
    {
      const size_t mark = scratch.size();
      const uint32_t written = pos;
      if (at(Kw::using_))
        parseUsing(header);
      else if (!((at(Kw::class_) || at(Kw::struct_) || at(Kw::union_)) && parseClassOrElaborated(scope, flags, header)))
        parseDeclarationInnerWithFlags(scope, header, flags);
      std::vector<Decl*> parsed;
      for (size_t i = mark; i < scratch.size(); ++i)
        parsed.push_back(static_cast<Decl*>(scratch[i]));
      scratch.resize(mark);
      if (inRecovery)
        return;
      for (Decl* d : parsed)
      {
        const QualifiedName* name = nullptr;
        bool defines = true;
        if (d->kind == NodeKind::ClassDecl)
        {
          name = &static_cast<ClassDecl*>(d)->name;
          defines = static_cast<ClassDecl*>(d)->isDefinition;
        }
        else if (d->kind == NodeKind::FunctionDecl)
          defines = static_cast<FunctionDecl*>(d)->body || (d->flags & (DF_Default | DF_Delete));
        else if (d->kind == NodeKind::VariableDecl && !(d->flags & DF_Typedef))
        {
          name = &static_cast<VariableDecl*>(d)->name;
          defines = static_cast<VariableDecl*>(d)->init != nullptr;
        }
        const char* wrong = nullptr;
        if (defines)
          wrong = "an explicit instantiation (`template` with no parameters after it) defines nothing: write `template <>` for a "
                  "specialization, the parameters for a template, or no `template`";
        else if (scope != Scope::Namespace)
          wrong = "an explicit instantiation is written at a file's top level or in a namespace, not in a class or a function";
        else if (name && (name->empty() || (name->parts.size() == 1 && !name->last().hasTemplateArgs)))
          wrong = d->kind == NodeKind::ClassDecl
                    ? "an explicit instantiation of a class names an instance of a class template, with its arguments: `template struct Registry<i32>;`"
                    : "an explicit instantiation of a variable names a static data member of a class template's instance: `template i32 Registry<i32>::count;`";
        else if (name && d->kind == NodeKind::VariableDecl && name->last().hasTemplateArgs)
          wrong = "the explicit instantiation of a variable template is not built yet (an instance that is used is made without it)";
        if (wrong)
        {
          if (isKpp())
            out.diagnostics.push_back({start, wrong});
          continue;
        }
        auto* instantiation = decl<ExplicitInstantiationDecl>(start);
        if (flags & DF_Extern)
          ; // (`extern template struct Registry<i32>;` instantiates nothing)
        else if (d->kind == NodeKind::ClassDecl)
        {
          NamedType* named = node<NamedType>(written);
          named->name = *name;
          instantiation->type = named;
        }
        else if (d->kind == NodeKind::VariableDecl)
        {
          NameExpr* named = node<NameExpr>(d->token);
          named->name = *name;
          instantiation->type = static_cast<VariableDecl*>(d)->type;
          instantiation->variable = named;
        }
        pushDecl(instantiation);
      }
    }

    void parseDeclarationInnerWithFlags(Scope scope, TemplateHeader templ, uint32_t flags)
    {
      // Re-enter the generic path with pre-parsed flags by temporarily stashing them: the
      // generic parser re-parses specifiers (none left), so just call it with templ.
      size_t mark = scratch.size();
      // (the attributes after a template's header, which parseTemplate's specifiers read: `template<class T> [[noreturn]]
      // void fail(T)`, `template<class T> [[nodiscard]] T make()`; until 2026-11-10 dropped)
      carriedAttributes = pendingAttributes;
      carriedFlags = flags; // (and its specifiers, for the checks made while parsing it)
      parseDeclarationInner(scope, templ);
      for (size_t i = mark; i < scratch.size(); ++i)
        static_cast<Decl*>(scratch[i])->flags |= flags;
    }

    Decl* parseTemplateParam()
    {
      uint32_t start = pos;
      TemplateParamDecl* p = decl<TemplateParamDecl>(start);
      // `typename EnableIf<(sizeof(T) > 2), int>::type = 0`: a constant parameter whose type is a typename-specifier,
      // not a type parameter (until 2026-11-10 "expected '>' after template parameters"; D's battery).
      bool typenameSpecifier = at(Kw::typename_) && (at(P::ColonColon, 1) || (atIdent(1) && (at(P::ColonColon, 2) || at(P::Less, 2))));
      if ((at(Kw::typename_) || at(Kw::class_)) && !typenameSpecifier)
      {
        advance();
        p->isType = true;
        if (accept(P::Ellipsis))
          p->isPack = true;
        if (atIdent())
        {
          p->name = tok().id;
          advance();
        }
        if (accept(P::Assign))
          if (Type* t = parseType()) // (a function type too: `template<typename = void()>`, Unreal's TaskDelegate.h)
            p->defaultArg = parseAliasSuffixes(t);
        return p;
      }
      if (at(Kw::template_))
      {
        // template<template<...> class T>
        advance();
        if (at(P::Less))
        {
          noteRole(pos, FormatTemplateOpen);
          advance();
          size_t mark = scratch.size();
          while (!at(P::Greater) && !at(TokenKind::End))
          {
            Decl* inner = parseTemplateParam();
            if (!inner)
              break;
            scratch.push_back(inner);
            if (!accept(P::Comma))
              break;
          }
          p->innerParams = makeSpan<Decl*>(mark);
          noteRole(pos, FormatTemplateClose);
          acceptTemplateClose();
        }
        if (!accept(Kw::class_))
          accept(Kw::typename_);
        if (accept(P::Ellipsis))
          p->isPack = true;
        if (atIdent())
        {
          p->name = tok().id;
          advance();
        }
        if (accept(P::Assign))
          if (Type* t = parseType()) // (a function type too: `template<typename = void()>`, Unreal's TaskDelegate.h)
            p->defaultArg = parseAliasSuffixes(t);
        return p;
      }
      // Non-type parameter (possibly a concept-constrained type parameter `Concept T`).
      p->isType = false;
      p->valueType = parseType(true, &p->isPack);
      if (!p->valueType)
      {
        error("expected template parameter");
        return nullptr;
      }
      if (accept(P::Ellipsis))
        p->isPack = true;
      if (at(P::LParen))
      {
        // `float (*func)(float, float)`: a declarator, a constant parameter of the type it builds (`float (*...funcs)(float)`: a pack).
        Declarator d;
        d.type = p->valueType;
        d.ofParameter = true;
        parseDeclarator(d, Scope::Local);
        p->valueType = d.type;
        p->isPack = p->isPack || d.isPack;
        if (!d.name.empty())
          p->name = d.name.last().symbol;
      }
      else if (atIdent())
      {
        p->name = tok().id;
        advance();
        // Constrained type parameter: `Concept<X> T` parsed as valueType=Concept, name=T.
        if (p->valueType->kind == NodeKind::NamedType && !typenameSpecifier)
          p->isType = true; // Heuristic: could also be `int N`; builtin types are not NamedType.
      }
      if (accept(P::Assign))
      {
        bool dummy = false;
        p->defaultArg = parseTemplateArgument(dummy);
      }
      return p;
    }

    // --- classes and enums ---

    // Returns true if a declaration was produced; false if this is an elaborated type specifier
    // that the caller should parse as a normal declaration (`struct X* p;`).
    // `union enum Property : u8 { { {Integer, int}, {Double, double}, {Text, String} } members... };`
    // (design.md 8.5): a class holding a tag and one alternative at a time. Desugared here into a
    // class with a nested kpp enum `Tag` of the alternatives' names (unscoped, so `Property::Integer`
    // names the tag value), a `tag` member and an anonymous union of one storage member per
    // alternative; the type checker and code generator add the tag-aware operations (p[Integer],
    // p == Integer, switch (p), construction, copying, destruction).
    bool parseTypedUnion(uint32_t flags, TemplateHeader templ)
    {
      uint32_t start = pos;
      advance(); // union
      advance(); // enum
      // `union enum class U`: the alternatives' names in U::Tag alone, as an enum class's, so that U's
      // own members may take them (InputAction's named constructors `InputAction::Build(...)`).
      bool scopedTag = accept(Kw::class_) || accept(Kw::struct_);
      skipAttributes();
      ClassDecl* c = decl<ClassDecl>(start);
      c->keyword = Kw::struct_;
      c->flags |= flags;
      setTemplateParams(c, templ.params);
      c->isTemplate = templ.present;
      c->isTypedUnion = true;
      // `union enum class alignas(4) U`: its alignment, as a class's (2026-11-25: it was skipped with the attributes,
      // silently, so the game's SignalIDBase came out 2-aligned)
      c->alignment = pendingAlignment;
      pendingAlignment = nullptr;
      if (!(atIdent() || at(P::ColonColon)) || !parseQualifiedName(c->name, true, false))
      {
        error("expected the name of the union enum");
        return true;
      }
      numberType(c, false);
      Type* underlying = nullptr;
      if (accept(P::Colon))
        underlying = parseType();
      // `inline(N)`: alternatives larger than N bytes kept on the heap (design.md 8.5, "inline(N)").
      if (at(Kw::inline_))
      {
        advance();
        if (expect(P::LParen, "expected '(' after inline: inline(N), the bytes an alternative may take in the union"))
        {
          c->inlineLimit = parseAssignment();
          expect(P::RParen, "expected ')' after inline(N)");
        }
      }
      if (at(P::Semi))
      {
        advance();
        pushDecl(c);
        return true;
      }
      if (!expect(P::LBrace, "expected '{' after union enum"))
        return true;
      c->isDefinition = true;
      Decl* savedParent = currentParent;
      Access savedAccess = currentAccess;
      LabelAudience savedAudience = std::exchange(currentAudience, LabelAudience()); // (a label's audience is its class's)
      uint32_t savedClassName = currentClassName;
      const int savedEnumBodies = std::exchange(enumBodies, 0); // (as a class's)
      currentParent = c;
      currentAccess = Access::Public;
      currentClassName = c->name.last().symbol;
      size_t mark = scratch.size();
      EnumDecl* tag = decl<EnumDecl>(start);
      numberType(tag, false);
      tag->isKpp = true;
      tag->isDefinition = true;
      tag->isClass = scopedTag;
      tag->underlying = underlying;
      NamePart tagPart;
      tagPart.symbol = kwTag;
      tag->name.parts = makeSpanOf(std::vector<NamePart>{tagPart});
      ClassDecl* storage = decl<ClassDecl>(start); // the anonymous union of the alternatives
      numberType(storage, true);
      storage->keyword = Kw::union_;
      storage->isDefinition = true;
      std::vector<Decl*> enumerators, alternatives;
      ClassDecl* voidClass = nullptr; // (the storage of void alternatives)
      // An alternative written as an anonymous struct: its index, name, name token and body's tokens ('{' to after '}').
      struct AnonymousAlternative { uint32_t index, name, nameToken, bodyStart, bodyEnd; };
      std::vector<AnonymousAlternative> anonymousAlternatives;
      if (expect(P::LBrace, "expected '{' before the alternatives of the union enum"))
      {
        bool failed = false; // (inside an alternative: skipped to the list's '}', one error for it)
        while (!at(P::RBrace) && !at(TokenKind::End))
        {
          if (!expect(P::LBrace, "expected '{' before an alternative"))
            break;
          // `{Name, type}`: the tag first, as an enumerator, then its type (kovarex 2026-11-17; the type came
          // first until then).
          if (!atIdent())
          {
            error("expected the name of the alternative: an alternative is written {Name, type}");
            failed = true;
            break;
          }
          uint32_t name = tok().id;
          uint32_t nameToken = pos;
          advance();
          if (!expect(P::Comma, "expected ',' between the name and the type of the alternative: an alternative is written {Name, type}"))
          {
            failed = true;
            break;
          }
          Type* type = nullptr;
          if (at(Kw::struct_) && at(P::LBrace, 1))
          {
            // `{Close, struct { Browsing browsing; Sound sound = Sound::Off; }}` (kovarex 2026-11-18, design.md 8.5): an
            // anonymous struct of data members, declared in the union as the struct `__Alt_Close` from the body's
            // tokens (below, before the union's own members), whose name messages show as `U::Close`.
            advance(); // struct
            uint32_t bodyStart = pos;
            skipBalanced();
            anonymousAlternatives.push_back({uint32_t(alternatives.size()), name, nameToken, bodyStart, pos});
            NamedType* named = node<NamedType>(nameToken);
            NamePart part;
            part.symbol = symbols.intern(std::string(alternativeStructPrefix) + std::string(symbols.name(name)));
            named->name.parts = makeSpanOf(std::vector<NamePart>{part});
            type = named;
          }
          else
          {
            type = parseType();
            if (!type)
            {
              error("expected the type of the alternative");
              failed = true;
              break;
            }
            type = parseTypeSuffixes(type);
          }
          const uint32_t alternativeEnd = pos;
          expect(P::RBrace, "expected '}' after the alternative");
          currentParent = tag;
          EnumeratorDecl* en = decl<EnumeratorDecl>(nameToken);
          en->name = name;
          currentParent = storage;
          VariableDecl* field = decl<VariableDecl>(nameToken);
          field->endToken = alternativeEnd;
          field->type = type;
          if (type->kind == NodeKind::BuiltinType && static_cast<BuiltinType*>(type)->keyword == Kw::void_)
          {
            // `{Stop, void}`: no value; stored as an empty class of the union's own, made once (design.md 8.5).
            if (!voidClass)
            {
              currentParent = c;
              voidClass = decl<ClassDecl>(start);
              numberType(voidClass, false);
              voidClass->keyword = Kw::struct_;
              voidClass->isDefinition = true;
              NamePart voidPart;
              voidPart.symbol = symbols.intern("__Void");
              voidClass->name.parts = makeSpanOf(std::vector<NamePart>{voidPart});
              currentParent = storage;
            }
            NamedType* voidType = node<NamedType>(nameToken);
            voidType->name.parts = voidClass->name.parts;
            field->type = voidType;
            field->voidAlternative = true;
          }
          NamePart fieldPart;
          fieldPart.symbol = symbols.intern("__alt_" + std::string(symbols.name(name)));
          field->name.parts = makeSpanOf(std::vector<NamePart>{fieldPart});
          currentParent = c;
          enumerators.push_back(en);
          alternatives.push_back(field);
          if (!accept(P::Comma))
            break;
        }
        for (int depth = 1; failed && !at(TokenKind::End) && !(depth == 0 && at(P::RBrace)); advance())
          depth += at(P::LBrace) ? 1 : at(P::RBrace) ? -1 : 0;
        expect(P::RBrace, "expected '}' after the alternatives of the union enum");
      }
      tag->enumerators = makeSpanOf(enumerators);
      checkEnumeratorsDeclaredOnce(enumerators, c->name.empty() || c->name.last().symbol == UINT32_MAX ? std::string_view("this typed union")
                                                                                                    : symbols.name(c->name.last().symbol));
      {
        currentParent = tag;
        size_t tagMark = scratch.size();
        // The Tag's checkValid, as every kpp enum's (kpp/typed_union_tag_check_valid): its tokens parsed here, before
        // the union's own members.
        insertCheckValid(start);
        uint32_t savedTagClassName = currentClassName;
        currentClassName = kwTag;
        ++enumBodies;
        parseDeclaration(Scope::Enum);
        --enumBodies;
        currentClassName = savedTagClassName;
        addEnumBuiltins(tag, start, tagMark);
        addEnumIsValid(tag, start, tagMark);
        tag->members = makeSpan<Decl*>(tagMark);
        currentParent = c;
      }
      storage->members = makeSpanOf(alternatives);
      c->tagEnum = tag;
      c->alternatives = storage->members;
      pushDecl(tag);
      if (voidClass)
        pushDecl(voidClass);
      VariableDecl* tagField = decl<VariableDecl>(start);
      NamedType* tagType = node<NamedType>(start);
      tagType->name.parts = makeSpanOf(std::vector<NamePart>{tagPart});
      tagField->type = tagType;
      NamePart tagFieldPart;
      tagFieldPart.symbol = kwTagField;
      tagField->name.parts = makeSpanOf(std::vector<NamePart>{tagFieldPart});
      c->tagField = tagField;
      uint32_t alternativesEnd = pos;
      {
        // `Tag tag() const { return __tag; }`: the alternative held (design.md 8.5).
        FunctionDecl* f = decl<FunctionDecl>(start);
        NamedType* result = node<NamedType>(start);
        result->name.parts = makeSpanOf(std::vector<NamePart>{tagPart});
        f->returnType = result;
        NamePart methodPart;
        methodPart.symbol = kwTagMethod;
        f->name.parts = makeSpanOf(std::vector<NamePart>{methodPart});
        f->flags |= DF_Const;
        NameExpr* field = node<NameExpr>(start);
        field->name.parts = makeSpanOf(std::vector<NamePart>{tagFieldPart});
        ReturnStmt* ret = node<ReturnStmt>(start);
        ret->value = field;
        BlockStmt* body = node<BlockStmt>(start);
        body->stmts = makeSpanOf(std::vector<Stmt*>{ret});
        f->body = body;
        pushDecl(f);
      }
      // `union enum class U`: a static creator per alternative, `U::Name(args...)` for `U(U::Tag::Name, args...)`
      // and `U::Name()` for a void one (kovarex, 2026-11-17: InputAction's 657 hand-written ones; design.md 8.5),
      // parsed from tokens written at the body's end, at the alternative's name. Only for a scoped tag: a plain
      // union enum's alternatives are its own names already.
      auto parseBody = [&]
      {
        while (!at(P::RBrace) && !at(TokenKind::End))
        {
          if (accept(P::Semi))
            continue;
          parseDeclaration(Scope::Class);
          if (inRecovery)
            break;
        }
      };
      // The anonymous structs' declarations, from their bodies' tokens, first in the union's body.
      {
        std::vector<Token> made;
        for (const AnonymousAlternative& a : anonymousAlternatives)
        {
          std::vector<Token> head = synthesize("struct " + std::string(alternativeStructPrefix) + std::string(symbols.name(a.name)), a.nameToken);
          made.insert(made.end(), head.begin(), head.end());
          made.insert(made.end(), toks.begin() + a.bodyStart, toks.begin() + a.bodyEnd);
          std::vector<Token> tail = synthesize(";", a.bodyEnd - 1);
          made.insert(made.end(), tail.begin(), tail.end());
        }
        toks.insert(toks.begin() + pos, made.begin(), made.end());
      }
      parseBody();
      // Each anonymous struct's members as its creator's parameters (below): the tokens of the type, the name, and a
      // default argument from its initializer. Data members alone, one per declaration (kovarex 2026-11-18, option 3A).
      struct CreatorParameter { uint32_t typeStart, nameToken, initStart, initEnd; bool braced; };
      std::unordered_map<uint32_t, std::vector<CreatorParameter>> anonymousParameters; // by the alternative's index
      std::vector<std::pair<uint32_t, std::string>> anonymousProblems;
      for (const AnonymousAlternative& a : anonymousAlternatives)
      {
        std::string alternative(symbols.name(a.name));
        uint32_t structSymbol = symbols.intern(std::string(alternativeStructPrefix) + alternative);
        ClassDecl* anonymous = nullptr;
        for (size_t i = mark; i < scratch.size() && !anonymous; ++i)
          if (scratch[i]->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(scratch[i])->name.parts.size() == 1 &&
              static_cast<ClassDecl*>(scratch[i])->name.parts[0].symbol == structSymbol)
            anonymous = static_cast<ClassDecl*>(scratch[i]);
        if (!anonymous)
          continue; // (an error in its body)
        auto problem = [&](uint32_t token, const std::string& what)
        {
          anonymousProblems.push_back({token, "the anonymous struct of the alternative " + alternative + " holds data members alone: " + what +
                                                " is not one (name the struct to give it one)"});
        };
        std::vector<VariableDecl*> fields;
        bool good = true;
        for (Decl* m : anonymous->members)
        {
          if (m->kind == NodeKind::VariableDecl && !(m->flags & (DF_Static | DF_Typedef)) && !static_cast<VariableDecl*>(m)->bitfield)
          {
            fields.push_back(static_cast<VariableDecl*>(m));
            continue;
          }
          good = false;
          if (m->kind == NodeKind::FunctionDecl)
            problem(m->token, (m->flags & (DF_Constructor | DF_Destructor))
                                ? "a constructor or destructor" : "a function");
          else if (m->kind == NodeKind::VariableDecl)
            problem(m->token, (m->flags & DF_Static) ? "a static member" : (m->flags & DF_Typedef) ? "a type" : "a bit-field");
          else
            problem(m->token, "a declaration of a type, alias or friend");
        }
        if (!good)
          continue;
        // The body's declarations, split at its ';'s (bodyStart is its '{').
        std::vector<std::pair<uint32_t, uint32_t>> pieces;
        int depth = 0;
        uint32_t from = a.bodyStart + 1;
        for (uint32_t i = a.bodyStart + 1; i + 1 < a.bodyEnd; ++i)
        {
          const Token& t = toks[i];
          if (t.is(P::LParen) || t.is(P::LBracket) || t.is(P::LBrace))
            ++depth;
          else if (t.is(P::RParen) || t.is(P::RBracket) || t.is(P::RBrace))
            --depth;
          else if (depth == 0 && t.is(P::Semi))
          {
            if (i > from)
              pieces.push_back({from, i});
            from = i + 1;
          }
        }
        if (pieces.size() != fields.size())
        {
          anonymousProblems.push_back({a.nameToken, "the anonymous struct of the alternative " + alternative +
                                                      " declares one member per declaration (its creator takes them as parameters)"});
          continue;
        }
        std::vector<CreatorParameter> parameters;
        for (size_t k = 0; k < fields.size() && good; ++k)
        {
          uint32_t symbol = fields[k]->name.empty() ? UINT32_MAX : fields[k]->name.last().symbol;
          CreatorParameter parameter{pieces[k].first, UINT32_MAX, UINT32_MAX, pieces[k].second, false};
          int level = 0;
          for (uint32_t i = pieces[k].first; i < pieces[k].second; ++i)
          {
            const Token& t = toks[i];
            if (level == 0 && (t.is(P::Assign) || t.is(P::LBrace)))
            {
              parameter.initStart = i;
              parameter.braced = t.is(P::LBrace);
              break;
            }
            if (t.is(P::LParen) || t.is(P::LBracket) || t.is(P::Less))
              ++level;
            else if (t.is(P::RParen) || t.is(P::RBracket) || t.is(P::Greater))
              --level;
            else if (t.is(P::Shr))
              level -= 2;
            else if (level == 0 && t.getKind() == TokenKind::Identifier && t.id == symbol)
              parameter.nameToken = i;
          }
          uint32_t declaratorEnd = parameter.initStart != UINT32_MAX ? parameter.initStart : pieces[k].second;
          if (parameter.nameToken == UINT32_MAX || parameter.nameToken == parameter.typeStart || parameter.nameToken + 1 != declaratorEnd)
          {
            // (an array, a function pointer's declarator: not a parameter as written)
            anonymousProblems.push_back({pieces[k].first, "the anonymous struct of the alternative " + alternative +
                                                            " has a member its creator cannot take as written: write its type before its name "
                                                            "(std::Array for an array)"});
            good = false;
            break;
          }
          parameters.push_back(parameter);
        }
        if (good)
          anonymousParameters[a.index] = std::move(parameters);
      }
      if (scopedTag && !inRecovery && !c->name.empty() && at(P::RBrace))
      {
        // A member the union declares itself with a creator's signature takes its place, as a class's own default
        // constructor or operator= does (kovarex 2026-11-17): `Name()` for a void alternative, a function of one
        // parameter pack (`template<typename... Args> Name(Args&&...)`) for one with a value; any other function of
        // that name is an overload beside the creator (InputAction's `SetCircuitModeOfOperation(EnumType, bool)`). A
        // data member or an alias of that name leaves no room for one.
        std::unordered_set<uint32_t> noParameters, onePack, notFunctions;
        for (size_t i = mark; i < scratch.size(); ++i)
        {
          Node* n = scratch[i];
          if (n->kind == NodeKind::FunctionDecl && !static_cast<FunctionDecl*>(n)->name.empty())
          {
            auto* f = static_cast<FunctionDecl*>(n);
            if (f->params.empty())
              noParameters.insert(f->name.last().symbol);
            else if (f->params.size() == 1 && static_cast<ParamDecl*>(f->params[0])->isPack)
              onePack.insert(f->name.last().symbol);
          }
          else if (n->kind == NodeKind::VariableDecl && !static_cast<VariableDecl*>(n)->name.empty())
            notFunctions.insert(static_cast<VariableDecl*>(n)->name.last().symbol);
          else if (n->kind == NodeKind::UsingAliasDecl)
            notFunctions.insert(static_cast<UsingAliasDecl*>(n)->name);
        }
        std::string u(symbols.name(c->name.last().symbol));
        std::vector<Token> made;
        for (size_t k = 0; k < enumerators.size(); ++k)
        {
          uint32_t symbol = static_cast<EnumeratorDecl*>(enumerators[k])->name;
          if (notFunctions.count(symbol) || (static_cast<VariableDecl*>(alternatives[k])->voidAlternative ? noParameters : onePack).count(symbol))
            continue;
          std::string name(symbols.name(static_cast<EnumeratorDecl*>(enumerators[k])->name));
          if (auto anonymous = anonymousParameters.find(uint32_t(k)); anonymous != anonymousParameters.end())
          {
            // An anonymous struct's creator takes its members, in order, as parameters written as the members are
            // (kovarex 2026-11-18, option 2D): those whose initializers end the list are default arguments, so that
            // `U::Close(Browsing::Yes)` leaves `Sound sound = Sound::Off` out; `U::Close()` default-constructs it. The
            // struct itself is built member-wise, a value for every member, as any struct's (design.md 30).
            const std::vector<CreatorParameter>& parameters = anonymous->second;
            size_t defaultsFrom = parameters.size();
            while (defaultsFrom > 0 && parameters[defaultsFrom - 1].initStart != UINT32_MAX)
              --defaultsFrom;
            uint32_t at = enumerators[k]->token;
            auto append = [&](const std::string& source)
            {
              std::vector<Token> one = synthesize(source, at);
              made.insert(made.end(), one.begin(), one.end());
            };
            append("public: static " + u + " " + name + "(");
            std::string arguments;
            for (size_t p = 0; p < parameters.size(); ++p)
            {
              const CreatorParameter& parameter = parameters[p];
              if (p)
                append(",");
              made.insert(made.end(), toks.begin() + parameter.typeStart, toks.begin() + parameter.nameToken + 1);
              if (p >= defaultsFrom)
              {
                if (parameter.braced)
                {
                  append("=");
                  made.insert(made.end(), toks.begin() + parameter.typeStart, toks.begin() + parameter.nameToken);
                }
                made.insert(made.end(), toks.begin() + parameter.initStart, toks.begin() + parameter.initEnd);
              }
              std::string parameterName(symbols.name(toks[parameter.nameToken].id));
              arguments += ", " + (toks[parameter.nameToken - 1].is(P::Amp) ? parameterName : "std::move(" + parameterName + ")");
            }
            append(") { return " + u + "(" + u + "::Tag::" + name + arguments + "); }");
            // And with no arguments, where some member has no default: the alternative default-constructed, as the
            // forwarding creator of a named struct gives it (kovarex 2026-11-18: `InputAction::OpenLogisticsGui()`
            // stays as it was written). A template, so that a struct that cannot be default-constructed is an error
            // only where it is asked for (no number in it: a synthesized token's spelling is its place's).
            if (defaultsFrom > 0 && !noParameters.count(symbol))
              append("public: template<typename __KppNoArguments = void> static " + u + " " + name + "() { return " + u + "(" + u + "::Tag::" + name + ", VariantAlternative<" + u +
                     "::Tag::" + name + ", " + u + ">()); }");
            continue;
          }
          std::string source = static_cast<VariableDecl*>(alternatives[k])->voidAlternative
                                 ? "public: static " + u + " " + name + "() { return " + u + "(" + u + "::Tag::" + name + "); }"
                                 : "public: template<typename... __KppArgs> requires (std::isConstructible<VariantAlternative<" + u + "::Tag::" + name + ", " + u +
                                     ">, __KppArgs&&...>) static " + u + " " + name + "(__KppArgs&&... __kpp_args) { return " + u + "(" + u +
                                     "::Tag::" + name + ", std::forward<__KppArgs>(__kpp_args)...); }"; // (std::forward: a static_cast<A&&> of an array reference is codegen's gap, language/static_cast_forwards_an_array_reference)
          std::vector<Token> one = synthesize(source, enumerators[k]->token);
          made.insert(made.end(), one.begin(), one.end());
        }
        toks.insert(toks.begin() + pos, made.begin(), made.end());
        parseBody();
      }
      // The tag and the alternatives' storage after the union's own data members (design.md 8.5):
      // members and tag share one head, as a hand-written tagged union has them (the game's
      // InputAction: a u64, a u16, the u16 tag and 112 bytes are 128; the tag first made 136).
      pushDecl(tagField);
      pushDecl(storage);
      tagField->endToken = storage->endToken = alternativesEnd; // (where they were written, not the union's end)
      for (const auto& [token, message] : anonymousProblems)
      {
        char* kept = static_cast<char*>(out.arena.allocate(message.size() + 1, 1));
        memcpy(kept, message.c_str(), message.size() + 1);
        errorAt(token, kept);
      }
      c->members = makeSpan<Decl*>(mark);
      membersHaveNoCLinkage(c->members);
      checkWhenClash(c);
      checkMembersDeclaredOnce(c);
      currentParent = savedParent;
      currentAccess = savedAccess;
      currentAudience = savedAudience;
      currentClassName = savedClassName;
      enumBodies = savedEnumBodies;
      expect(P::RBrace, "expected '}' to close the union enum");
      skipAttributes();
      pushDecl(c);
      accept(P::Semi);
      return true;
    }

    bool testsEnabled() const
    {
      auto it = config ? config->find("tests") : ConfigValues::const_iterator();
      return config && it != config->end() && it->second.number != 0;
    }

    // `name(args)`, a call the parser writes itself.
    CallExpr* syntheticCall(uint32_t token, const char* name, std::vector<Expr*> args)
    {
      CallExpr* c = node<CallExpr>(token);
      NameExpr* callee = node<NameExpr>(token);
      NamePart part;
      part.symbol = symbols.intern(name);
      callee->name.parts = makeSpanOf(std::vector<NamePart>{part});
      c->callee = callee;
      c->args = makeSpanOf(args);
      return c;
    }

    // The suffix that names a file's next test-related declaration: the hash of its path and a count of that name, after the
    // test's (or generator's) own name and `__` when it has one, `Name__<hash>_<n>`: the debugger and a stack trace
    // show that name alone (readableGeneratedName, tests.hpp; kovarex, 2026-11-22: "Why is the test name some random
    // hexdec?").
    std::string testSuffix(const std::string& name = {})
    {
      uint64_t h = 1469598103934665603ull;
      for (unsigned char c : out.path)
        h = (h ^ c) * 1099511628211ull;
      char suffix[40];
      snprintf(suffix, sizeof suffix, "%016llx_%u", (unsigned long long)h, testNames[name]++);
      return name.empty() ? std::string(suffix) : name + "__" + suffix;
    }

    // The tokens of source, which the parser writes (identifiers, keywords and punctuators), each
    // located at token `like`. Each `__kpp_text_slot` becomes the next of texts: after `__kpp_text`,
    // parsePrimary reads it as its spelling as a string literal (a NameofExpr of a text).
    // Inserts at pos the tokens of an enum's generated `template<class X> E checkValid() const` (design.md 8.4), at start's place.
    void insertCheckValid(uint32_t start)
    {
      std::vector<Token> made = synthesize(
        "template<typename __KppException> This checkValid() const { if (!this.isValid()) throw __KppException(std::toString("
        "__kpp_text __kpp_text_slot, qualifiednameof(This), __kpp_text __kpp_text_slot, i64(std::UnderlyingType<This>(this)), "
        "__kpp_text __kpp_text_slot)); return this; }",
        start, {"Invalid ", " value: ", "."});
      toks.insert(toks.begin() + pos, made.begin(), made.end());
    }

    std::vector<Token> synthesize(const std::string& source, uint32_t like, const std::vector<std::string>& texts = {})
    {
      LexResult lexed = lex(source, symbols);
      std::vector<Token> result;
      size_t next = 0;
      for (Token t : lexed.tokens)
      {
        if (t.getKind() == TokenKind::End)
          break;
        if (t.getKind() == TokenKind::Identifier && t.id == kwTextSlot && next < texts.size())
          t.id = symbols.intern(texts[next++]);
        t.offset = toks[like].offset;
        t.length = toks[like].length;
        t.spliced = 0;
        result.push_back(t);
      }
      return result;
    }

    // f, whose body opens at pos, is test code (design.md 8.7). A test function, which a test may
    // call, starts with a frame for its "called from" line; a test's own body and what the parser
    // wrote around it are called by the runner, and the interpreter runs no frame.
    void markTestFunction(FunctionDecl* f)
    {
      f->testCode = 1;
      std::string_view name = f->name.empty() || f->name.last().symbol == UINT32_MAX ? std::string_view() : symbols.name(f->name.last().symbol); // (an operator has none)
      if (testBodies.count(pos) || name.substr(0, 5) == "__kpp" || (f->flags & (DF_Constexpr | DF_Consteval)))
        return;
      f->testCode = 2;
      std::vector<Token> frame = synthesize("__KppTestFrame __kpp_frame;", pos);
      toks.insert(toks.begin() + pos + 1, frame.begin(), frame.end());
    }

    // The index of the token that closes the bracket at open (the end token when none does).
    uint32_t closingToken(uint32_t open) const
    {
      P o = P(toks[open].id);
      P c = o == P::LParen ? P::RParen : o == P::LBracket ? P::RBracket : P::RBrace;
      int level = 0;
      for (uint32_t i = open; i < toks.size(); ++i)
      {
        if (toks[i].getKind() == TokenKind::End)
          return i;
        if (toks[i].is(o))
          ++level;
        else if (toks[i].is(c) && --level == 0)
          return i;
      }
      return uint32_t(toks.size() - 1);
    }

    // The source text of tokens [from, to).
    // The statement s, its tokens [start, pos), holds `u[]`s (everyAlternative from everyMark on): writes it as a switch on
    // u's tag with a case per alternative, `u[]` read as `u[a]` in each (design.md 8.5), and says whether it did. u is
    // evaluated once, before the switch. An expression statement and a return are each case's statement; a variable's
    // initializer and an if's or while's condition are a lambda's switch, called where they are (the variable's declared
    // type, or bool, its return type). Any other place is an error.
    bool writeEveryAlternative(Stmt* s, uint32_t start, size_t everyMark)
    {
      uint32_t end = pos;
      std::vector<EveryAlternative> found(everyAlternative.begin() + everyMark, everyAlternative.end());
      std::sort(found.begin(), found.end(), [](const EveryAlternative& a, const EveryAlternative& b) { return a.valueStart < b.valueStart; });
      // (a postfix chain parsed twice, a for's header tried as a range-for first, recorded its `u[]` twice; one read as an
      // expression and then as a type, `isConstructible<int[], int>`, is no `u[]` of the statement read)
      found.erase(std::unique(found.begin(), found.end(), [](const EveryAlternative& a, const EveryAlternative& b) { return a.valueStart == b.valueStart && a.open == b.open; }),
                  found.end());
      std::unordered_set<uint32_t> read;
      forEachNode(s, [&](Node* n) {
        if (n->kind == NodeKind::IndexExpr && static_cast<IndexExpr*>(n)->args.empty())
          read.insert(n->token);
      });
      found.erase(std::remove_if(found.begin(), found.end(), [&](const EveryAlternative& a) { return !read.count(a.open); }), found.end());
      // (in a declaration, a `[]` before its `=` is the declared type's: `TUniquePtr<uint8[]> Buffer(new uint8[n]);`,
      // Unreal's, `std::UniquePtr<u8[]> b;`, whose template argument the parse also tried as an expression; until
      // 2026-11-24 "u[] in a declaration is written in the initializer of one variable")
      if (s->kind == NodeKind::DeclStmt)
      {
        uint32_t eq = end;
        for (uint32_t k = start; k < end; ++k)
        {
          if (toks[k].is(P::Assign))
          {
            eq = k;
            break;
          }
          if (toks[k].is(P::LParen) || toks[k].is(P::LBracket) || toks[k].is(P::LBrace))
            k = closingToken(k);
        }
        found.erase(std::remove_if(found.begin(), found.end(), [&](const EveryAlternative& a) { return a.open < eq; }), found.end());
      }
      if (found.empty())
        return false;
      const EveryAlternative& first = found[0];
      for (const EveryAlternative& f : found)
      {
        bool same = f.open - f.valueStart == first.open - first.valueStart;
        for (uint32_t k = 0; same && k < f.open - f.valueStart; ++k)
          same = toks[f.valueStart + k].getKind() == toks[first.valueStart + k].getKind() && toks[f.valueStart + k].id == toks[first.valueStart + k].id;
        if (!same)
        {
          errorAt(f.open, "u[] of two different values in one statement: the statement is repeated once per alternative of one typed union "
                          "(design.md 8.5); write the other in a statement of its own");
          return false;
        }
        if (&f != &first && f.valueStart < first.open + 2)
        {
          errorAt(f.open, "u[] inside the value of another u[]: write the inner one in a statement of its own (design.md 8.5)");
          return false;
        }
      }
      uint32_t n = ++everyAlternativeCount;
      std::string u = "__kpp_union" + std::to_string(n), a = "__kpp_alternative" + std::to_string(n);
      std::vector<Token> made;
      auto append = [&](const std::string& source) {
        std::vector<Token> t = synthesize(source, first.open);
        made.insert(made.end(), t.begin(), t.end());
      };
      auto copy = [&](uint32_t from, uint32_t to) { made.insert(made.end(), toks.begin() + from, toks.begin() + to); };
      // The tokens [from, to) with each `u[]` written `__kpp_unionN[__kpp_alternativeN]`.
      auto region = [&](uint32_t from, uint32_t to) {
        uint32_t k = from;
        for (const EveryAlternative& f : found)
        {
          copy(k, f.valueStart);
          append(u + "[" + a + "]");
          k = f.open + 2;
        }
        copy(k, to);
      };
      auto head = [&]() {
        append("auto&& " + u + " =");
        copy(first.valueStart, first.open);
        append("; switch (" + u + ".tag()) { for constexpr (auto " + a + " : alternatives(" + u + ")) case " + a + ".tag:");
      };
      auto depthZero = [&](uint32_t from, uint32_t to, P p) -> uint32_t { // the first p at depth 0 in [from, to), or to
        for (uint32_t k = from; k < to; ++k)
        {
          if (toks[k].is(p))
            return k;
          if (toks[k].is(P::LParen) || toks[k].is(P::LBracket) || toks[k].is(P::LBrace))
            k = closingToken(k);
        }
        return to;
      };
      const char* where = "u[] (its statement once per alternative of a typed union, design.md 8.5) is written in an expression statement, a "
                          "return, a variable's initializer or an if's or while's condition";
      if (s->kind == NodeKind::ExprStmt || s->kind == NodeKind::ReturnStmt)
      {
        append("{");
        head();
        region(start, end);
        append("} }");
      }
      else if (s->kind == NodeKind::DeclStmt)
      {
        uint32_t eq = depthZero(start, first.valueStart, P::Assign);
        if (eq == first.valueStart || eq < start + 2 || toks[eq - 1].getKind() != TokenKind::Identifier || !toks[end - 1].is(P::Semi) ||
            depthZero(eq + 1, end - 1, P::Comma) != end - 1)
        {
          errorAt(first.open, "u[] in a declaration is written in the initializer of one variable, `T x = ... u[] ...;` (design.md 8.5)");
          return false;
        }
        for (uint32_t k = start; k < eq - 1; ++k)
          if (toks[k].getKind() == TokenKind::Keyword && (toks[k].id == uint32_t(Kw::static_) || toks[k].id == uint32_t(Kw::constexpr_) ||
                                                          toks[k].id == uint32_t(Kw::thread_local_) || toks[k].id == uint32_t(Kw::extern_)))
          {
            errorAt(first.open, "u[] in the initializer of a static, constexpr, thread_local or extern variable (design.md 8.5)");
            return false;
          }
          else if (toks[k].getKind() == TokenKind::Keyword && toks[k].id == uint32_t(Kw::auto_))
          {
            errorAt(first.open, "u[] in the initializer of an auto variable: write the variable's type, which each alternative's value "
                                "converts to (design.md 8.5)");
            return false;
          }
        copy(start, eq + 1);
        append("[&]() ->");
        copy(start, eq - 1);
        append("{");
        head();
        append("return");
        region(eq + 1, end - 1);
        append("; } }();");
      }
      else if ((s->kind == NodeKind::IfStmt || s->kind == NodeKind::WhileStmt) && toks[start].getKind() == TokenKind::Keyword &&
               (toks[start].id == uint32_t(Kw::if_) || toks[start].id == uint32_t(Kw::while_)) && toks[start + 1].is(P::LParen))
      {
        uint32_t open = start + 1, close = closingToken(open);
        if (found.back().open > close || depthZero(open + 1, close, P::Semi) != close)
        {
          errorAt(first.open, where);
          return false;
        }
        copy(start, open + 1);
        append("[&]() -> bool {");
        head();
        append("return");
        region(open + 1, close);
        append("; } }()");
        copy(close, end);
      }
      else
      {
        errorAt(first.open, where);
        return false;
      }
      toks.erase(toks.begin() + start, toks.begin() + end);
      toks.insert(toks.begin() + start, made.begin(), made.end());
      return true;
    }

    std::string tokensText(uint32_t from, uint32_t to) const
    {
      if (from >= to)
        return std::string();
      return std::string(text + toks[from].offset, toks[to - 1].offset + toks[to - 1].length - toks[from].offset);
    }

    // Replaces tokens [from, open) by head and puts tail after the token closing the brace at open:
    // the parser then reads what they spell, the body between them as written. The body's '{' is
    // a test's (testBodies): check, require and fail are statements in it.
    void spliceAround(uint32_t from, uint32_t open, const std::vector<Token>& head, const std::vector<Token>& tail)
    {
      uint32_t close = closingToken(open);
      toks.erase(toks.begin() + from, toks.begin() + open);
      toks.insert(toks.begin() + from, head.begin(), head.end());
      uint32_t newOpen = from + uint32_t(head.size());
      uint32_t newClose = close - (open - from) + uint32_t(head.size());
      toks.insert(toks.begin() + newClose + 1, tail.begin(), tail.end());
      testBodies.insert(newOpen);
      pos = from;
    }

    // `flags NAME : STORAGE { A, B = 3, C = A };` at pos (design.md 27), its flags in a block of their own
    // when members follow them (`flags NAME { { A, B } MEMBERS };`, as a kpp enum's values): rewritten as the
    // class it stands for, which the parser then reads. The class keeps the set in `__kpp_bits`, a
    // STORAGE; each flag is a static constexpr set of its one bit, located at its name (as the class's
    // name is); the operators, has, hasAny, set, clear, empty, bits, fromBits and appendTo (the names of the set flags,
    // `A | C`, `{}` for none) are written for it. A flag's bit is the one after the last flag's that was
    // no second name (the first's 0), or `= N`; `= OTHER` names OTHER's bit again. The class tells its
    // flags to the debugger's view (ClassDecl::flagBits). False after an error that leaves no declaration.
    bool spliceFlags()
    {
      uint32_t from = pos;
      noteWord(from);
      uint32_t nameToken = from + 1, i = from + 2;
      // The problems found, each at a token of the declaration: reported once it is the class, at the token
      // there that stands for it (its name, a flag's, or an empty declaration `;` located at it).
      std::vector<std::pair<uint32_t, std::string>> problems;
      auto problem = [&](uint32_t at, std::string message) { problems.push_back({at, std::move(message)}); };
      std::string storage = "u32";
      int width = 32;
      if (toks[i].is(P::Colon))
      {
        ++i;
        std::string written = tokensText(i, i + 1);
        width = written == "u8" ? 8 : written == "u16" ? 16 : written == "u32" ? 32 : written == "u64" ? 64 : 0;
        if (width)
          storage = written;
        else
        {
          problem(nameToken, "a flags declaration's storage is u8, u16, u32 or u64");
          width = 32;
        }
        ++i;
      }
      if (!toks[i].is(P::LBrace))
      {
        pos = i;
        error("expected '{' and the flags");
        return false;
      }
      uint32_t open = i, close = closingToken(open);
      bool block = toks[open + 1].is(P::LBrace);
      uint32_t listClose = block ? closingToken(open + 1) : close;
      std::string name(symbols.name(toks[nameToken].id));
      struct Written { uint32_t token; int bit; bool alias; uint32_t other = 0; }; // (other: the token naming an alias's flag)
      std::vector<Written> written;
      std::vector<int> owner(64, -1); // each bit's first flag
      int next = 0;
      for (uint32_t k = open + (block ? 2 : 1); k < listClose;)
      {
        if (toks[k].getKind() != TokenKind::Identifier)
        {
          problem(k, "expected the name of a flag");
          break;
        }
        Written f{k, next, false};
        std::string flag(symbols.name(toks[k].id));
        ++k;
        if (toks[k].is(P::Assign))
        {
          ++k;
          std::string value = tokensText(k, k + 1);
          if (toks[k].getKind() == TokenKind::Number)
          {
            char* end = nullptr;
            unsigned long long n = strtoull(value.c_str(), &end, 0);
            if (*end || n > 255)
              problem(f.token, ("the bit of " + flag + " is a number (0 is the first bit) or the name of a flag before it"));
            f.bit = int(n > 255 ? 255 : n);
          }
          else if (toks[k].getKind() == TokenKind::Identifier)
          {
            f.alias = true;
            f.other = k;
            f.bit = -1;
            for (const Written& w : written)
              if (toks[w.token].id == toks[k].id)
                f.bit = w.bit;
            if (f.bit < 0)
              problem(f.token, (value + " is no flag of " + name + " before " + flag + ": `" + flag + " = OTHER` names OTHER's bit again"));
          }
          else
            problem(f.token, ("the bit of " + flag + " is a number (0 is the first bit) or the name of a flag before it"));
          ++k;
        }
        bool fine = f.bit >= 0;
        for (const Written& w : written)
          if (toks[w.token].id == toks[f.token].id)
          {
            problem(f.token, ("the flag " + flag + " is declared already"));
            fine = false;
          }
        static const char* const generated[] = {"Storage", "fromBits", "bits", "empty", "has", "hasAny", "set", "clear", "appendTo", "__kpp_bits", "__KppBits", "__KppBit"};
        for (const char* g : generated)
          if (flag == g)
          {
            problem(f.token, ("a flag named " + flag + " (" + name + "'s " + flag + " is written for every flags declaration)"));
            fine = false;
          }
        if (fine && f.bit >= width)
        {
          problem(f.token, ("the bit " + std::to_string(f.bit) + " of " + flag + " is outside " + name + "'s storage, " + storage + " (bits 0 to " +
                                std::to_string(width - 1) + ")"));
          fine = false;
        }
        if (fine && !f.alias && owner[f.bit] >= 0)
        {
          std::string first(symbols.name(toks[written[owner[f.bit]].token].id));
          problem(f.token, ("the bit " + std::to_string(f.bit) + " of " + flag + " is " + first + "'s already: `" + flag + " = " + first +
                                "` names it again"));
          fine = false;
        }
        if (fine)
        {
          if (!f.alias)
          {
            owner[f.bit] = int(written.size());
            next = f.bit + 1;
          }
          written.push_back(f);
        }
        if (toks[k].is(P::Comma))
          ++k;
        else if (k != listClose)
        {
          problem(k, "expected ',' or '}' after a flag");
          break;
        }
      }

      // (A token the parser writes has no spelling of its own, so the class has no literals: the bits are the
      // values of an enumeration's names, b0 to the last bit, the texts `__kpp_text` slots, 0 is `Storage()`.)
      const std::string& n = name;
      std::vector<std::string> texts;
      auto text = [&](std::string written)
      {
        texts.push_back(std::move(written));
        return std::string("__kpp_text __kpp_text_slot");
      };
      auto bit = [&](int b) { return n + "::__kpp_bit(" + n + "::__KppBit::b" + std::to_string(b) + ")"; };
      int last = -1;
      for (const Written& w : written)
        last = std::max(last, w.bit);
      std::string declared = "Storage()";
      for (const Written& w : written)
        if (!w.alias)
          declared += " | " + bit(w.bit);
      std::string set = "Storage(this.__kpp_bits ";
      std::vector<Token> made;
      auto append = [&](std::vector<Token> more) { made.insert(made.end(), more.begin(), more.end()); };
      auto copy = [&](uint32_t a, uint32_t b) { made.insert(made.end(), toks.begin() + a, toks.begin() + b); };
      append(synthesize("class", from));
      copy(nameToken, nameToken + 1);
      copy(open, open + 1); // (the declaration's own brace: the formatter's, a class body's)
      std::string body = "public: using Storage = " + storage + "; ";
      if (last >= 0)
      {
        body += "enum class __KppBit : u8 { ";
        for (int b = 0; b <= last; ++b)
          body += "b" + std::to_string(b) + ", ";
        body += "}; static constexpr Storage __kpp_bit(__KppBit at) { return Storage(Storage(true) << u8(at)); } ";
      }
      // A default constructor among the members replaces the generated one (a set that starts with flags set:
      // CraftingMachineFlags' FULL_DIRTY): `NAME(` `)` at the members' own level, not after `~`, `::` or `.`.
      bool ownDefault = false;
      if (block)
        for (uint32_t k = listClose + 1, level = 0; k + 2 < close && !ownDefault; ++k)
        {
          if (toks[k].is(P::LBrace) || toks[k].is(P::LParen) || toks[k].is(P::LBracket))
            ++level;
          else if ((toks[k].is(P::RBrace) || toks[k].is(P::RParen) || toks[k].is(P::RBracket)) && level > 0)
            --level;
          else if (level == 0 && toks[k].getKind() == TokenKind::Identifier && toks[k].id == toks[nameToken].id && toks[k + 1].is(P::LParen) &&
                   toks[k + 2].is(P::RParen) && !toks[k - 1].is(P::Tilde) && !toks[k - 1].is(P::ColonColon) && !toks[k - 1].is(P::Dot))
            ownDefault = true;
        }
      body += "static constexpr Storage __kpp_declared = Storage(" + declared + "); " +
        (ownDefault ? std::string() : "constexpr " + n + "() = default; ") +
        // (fromBits makes the set from its bits alone, not through a default constructor of the members': that one may
        // name a flag, whose constant fromBits makes)
        "struct __KppBits {}; constexpr " + n + "(" + n + "::__KppBits, Storage value) : __kpp_bits(value) {} " +
        "static constexpr " + n + " fromBits(Storage value) { return " + n + "(" + n + "::__KppBits(), value); } " +
        "constexpr Storage bits() const { return this.__kpp_bits; } " +
        "constexpr bool empty() const { return this.__kpp_bits == Storage(); } " +
        "constexpr bool has(" + n + " other) const { return (this.__kpp_bits & other.__kpp_bits) == other.__kpp_bits; } " +
        "constexpr bool hasAny(" + n + " other) const { return (this.__kpp_bits & other.__kpp_bits) != Storage(); } " +
        "void set(" + n + " other, bool on = true) { this.__kpp_bits = on ? " + set + "| other.__kpp_bits) : " + set + "& ~other.__kpp_bits); } " +
        "void clear(" + n + " other) { this.__kpp_bits = " + set + "& ~other.__kpp_bits); } ";
      for (const char* op : {"|", "&", "^"})
        body += std::string("constexpr ") + n + " operator" + op + "(" + n + " other) const { return " + n + "::fromBits(" + set + op + " other.__kpp_bits)); } " +
                n + "& operator" + op + "=(" + n + " other) { this.__kpp_bits = " + set + op + " other.__kpp_bits); return this; } ";
      body += "constexpr " + n + " operator~() const { return " + n + "::fromBits(Storage(~this.__kpp_bits & " + n + "::__kpp_declared)); } " +
              "constexpr bool operator==(const " + n + "&) const = default; " +
              "constexpr operator bool() const { return this.__kpp_bits != Storage(); } " +
              "void appendTo(std::String& out) const { bool first = true; ";
      for (const Written& w : written)
        if (!w.alias)
        {
          std::string flag(symbols.name(toks[w.token].id));
          std::string alone = text(flag), after = text(" | " + flag); // (in this order: the slots' order)
          body += "if ((this.__kpp_bits & " + bit(w.bit) + ") != Storage()) { out.append(first ? " + alone + " : " + after + "); first = false; } ";
        }
      std::string separator = text(" | "), none = text("{}");
      body += "Storage rest = Storage(this.__kpp_bits & ~" + n + "::__kpp_declared); " +
              "if (rest != Storage()) { if (!first) out.append(" + separator + "); out.append(std::toString(u64(rest))); first = false; } if (first) out.append(" + none + "); } ";
      append(synthesize(body, from, texts));
      std::vector<ClassDecl::Flag> flagsOf;
      for (const Written& w : written)
      {
        append(synthesize("static constexpr " + n, w.token));
        copy(w.token, w.token + 1);
        if (w.alias)
        {
          // (the flag it names again, written as its name: a reference to it, which the editor finds and renames)
          append(synthesize("= " + n + "::", w.other));
          copy(w.other, w.other + 1);
          append(synthesize(";", w.other));
        }
        else
          append(synthesize("= " + n + "::fromBits(" + bit(w.bit) + ");", w.token));
        flagsOf.push_back({toks[w.token].id, uint8_t(w.bit), w.alias});
      }
      std::unordered_map<uint32_t, uint32_t> at; // a problem's token -> its place in made
      at[nameToken] = 1;
      for (const Written& w : written)
        for (uint32_t m = 0; m < made.size(); ++m)
          if (made[m].offset == toks[w.token].offset && made[m].getKind() == TokenKind::Identifier && made[m].id == toks[w.token].id)
            at[w.token] = m;
      for (const auto& [token, message] : problems)
        if (!at.count(token))
        {
          at[token] = uint32_t(made.size());
          append(synthesize(";", token));
        }
      append(synthesize("private: Storage __kpp_bits = Storage(); public:", from));
      if (block)
        copy(listClose + 1, close);
      toks.erase(toks.begin() + from, toks.begin() + close);
      toks.insert(toks.begin() + from, made.begin(), made.end());
      pos = from;
      pendingFlags = std::move(flagsOf);
      pendingFlagsAt = from;
      for (const auto& [token, message] : problems)
      {
        char* kept = static_cast<char*>(out.arena.allocate(message.size() + 1, 1));
        memcpy(kept, message.c_str(), message.size() + 1);
        errorAt(from + at[token], kept);
      }
      return true;
    }

    // Format mode: token i's role (ParsedFile::formatRoles), on a token of the source (a synthesized
    // token, at another token's place, has none). A node's (first) keeps the first node made at the
    // token: what the parser makes there afterwards (a check's comparison call, a generic lambda's
    // invented type at its `&`) is no role of the token's.
    void noteRole(uint32_t i, uint8_t role, bool first = false)
    {
      if (!roles || i >= toks.size())
        return;
      const Token& t = toks[i];
      std::string_view written(text + t.offset, t.length);
      if ((t.getKind() == TokenKind::Punctuator && written == punctuatorSpelling(P(t.id))) ||
          (t.getKind() == TokenKind::Keyword && written == keywordSpelling(Kw(t.id))))
        if (!first || (*roles)[t.offset] == 0)
          (*roles)[t.offset] = role;
    }

    // kpp's own word at token `at`, where the parser takes it as one (ParsedFile::kppWords).
    void noteWord(uint32_t at)
    {
      out.kppWords.push_back(toks[at].offset);
    }

    // Test code skipped without --tests, tokens [from, to]: its words where a --tests parse takes them,
    // told by their neighbours (the parser reads none of it). In a suite, a declaration's `test` and
    // `generate`; in any of it, the statements check, require, fail, assert, release_assert and
    // fallthrough, and requireThrows<, checkThrows< and nameof( not after `.`, `->` or `::`.
    void noteSkippedTestWords(uint32_t from, uint32_t to)
    {
      auto ident = [&](uint32_t i, uint32_t symbol) { return toks[i].getKind() == TokenKind::Identifier && toks[i].id == symbol; };
      auto member = [&](uint32_t i) { return i > 0 && (toks[i - 1].is(P::Dot) || toks[i - 1].is(P::Arrow) || toks[i - 1].is(P::SafeArrow) || toks[i - 1].is(P::ColonColon)); };
      // A statement or declaration starts at i: after `;`, a brace, `else`, `do`, or the `)` that closes
      // the condition of an if, while, for or switch.
      auto starts = [&](uint32_t i)
      {
        const Token& p = toks[i - 1];
        if (p.is(P::Semi) || p.is(P::LBrace) || p.is(P::RBrace) || p.is(Kw::else_) || p.is(Kw::do_))
          return true;
        if (!p.is(P::RParen))
          return false;
        int level = 0;
        for (uint32_t k = i - 1; k > from; --k)
          if (toks[k].is(P::RParen))
            ++level;
          else if (toks[k].is(P::LParen) && --level == 0)
            return toks[k - 1].is(Kw::if_) || toks[k - 1].is(Kw::while_) || toks[k - 1].is(Kw::for_) || toks[k - 1].is(Kw::switch_);
        return false;
      };
      for (uint32_t i = from + 1; i < to && toks[i].getKind() != TokenKind::End; ++i)
      {
        if (toks[i].getKind() != TokenKind::Identifier)
          continue;
        const Token& next = toks[i + 1];
        if ((ident(i, kwCheck) || ident(i, kwRequire) || ident(i, kwFail) || ident(i, kwAssert) || ident(i, kwReleaseAssert)) && next.is(P::LParen) && starts(i))
          noteWord(i);
        else if (ident(i, kwFallthrough) && next.is(P::Semi) && starts(i))
          noteWord(i);
        else if ((ident(i, kwRequireThrows) || ident(i, kwCheckThrows)) && next.is(P::Less) && !member(i))
          noteWord(i);
        else if ((ident(i, kwNameof) || ident(i, kwQualifiedNameof)) && next.is(P::LParen) && !member(i))
          noteWord(i);
        else if ((ident(i, kwTest) || ident(i, kwGenerate)) && starts(i) && toks[i - 1].getKind() == TokenKind::Punctuator &&
                 (next.getKind() == TokenKind::Identifier || next.getKind() == TokenKind::Keyword))
          noteWord(i);
      }
    }

    // `test Name { ... }` and `test Name : Fixture(arguments) { ... }` (design.md 8.6, 8.7), at
    // namespace scope (in a suite or not) or in a class (no fixture there). Without --tests
    // (config::tests) it is skipped. With it the parser writes, in tokens it then reads:
    //   void __kpp_test_S() { body }
    //   [[maybe_unused]] [[__kpp_startup]] void __kpp_test_registered_S() { __kppRegisterTest(&__kpp_test_S, "Name", "Suite"); }
    // (static in a class), whose caller location (the registration's) is the test's. The registration runs at startup
    // (ATTR_Startup, Emitter::ctorsText), and is a whole function a compile server adds and removes with the test (until
    // 2026-11-22 a global: a test added, removed or renamed built the program from scratch, 18 s of the game's tests).
    // S is the test's name and a count of that name in the file (testSuffix): one test added leaves the others' as they were. With a fixture
    // the body is a member of a class derived from it, which the test function builds and runs:
    //   class __kpp_fixture_S : public Fixture { public: __kpp_fixture_S() : Fixture(arguments) {}
    //     void __kpp_body() { body } };
    //   void __kpp_test_S() { __kppRunFixture<__kpp_fixture_S>("Fixture"); }
    void parseTest(Scope scope)
    {
      uint32_t from = pos;
      if (at(TokenKind::String, 1))
      {
        error("a test's name is an identifier, not a string (design.md 8.7)");
        advance();
        advance();
        if (at(P::LBrace))
          skipBalanced();
        return;
      }
      uint32_t nameToken = pos + 1;
      std::string name(symbols.name(toks[nameToken].id));
      uint32_t i = nameToken + 1, fixtureFrom = 0, fixtureTo = 0, argumentsFrom = 0, argumentsTo = 0;
      if (toks[i].is(P::Colon))
      {
        fixtureFrom = ++i;
        while (i < toks.size() && !toks[i].is(P::LBrace) && !toks[i].is(P::LParen) && toks[i].getKind() != TokenKind::End)
          ++i;
        fixtureTo = i;
        if (toks[i].is(P::LParen))
        {
          uint32_t close = closingToken(i);
          argumentsFrom = i + 1;
          argumentsTo = close;
          i = close + 1;
        }
      }
      if (!toks[i].is(P::LBrace) || (fixtureFrom && fixtureFrom == fixtureTo))
      {
        pos = i;
        error(fixtureFrom ? "expected a fixture's class and then the test's '{'" : "expected '{' to begin the test");
        recover();
        return;
      }
      if (roles)
      {
        // Format mode: the body as written, no function around it.
        pos = i;
        bool savedInTest = inTest;
        inTest = true;
        parseBlock();
        inTest = savedInTest;
        return;
      }
      if (!testsEnabled())
      {
        pos = i;
        noteSkippedTestWords(pos, closingToken(pos));
        skipBalanced();
        return;
      }
      if (scope == Scope::Class && currentParent && currentParent->isTemplate)
        error("a test in a class template (a test belongs to one class)");
      if (scope == Scope::Class && fixtureFrom)
        error("a test in a class takes no fixture (it sees the class's members)");
      if (currentSuite)
        currentSuite->tests.push_back({toks[nameToken].id, nameToken});
      std::string suffix = testSuffix(name);
      std::string isStatic = scope == Scope::Class ? "static " : "";
      std::string suite = currentSuite ? std::string(symbols.name(currentSuite->name)) : std::string();
      // (`This::` in a class: a bare name is never a member under --this-reference, design.md 23c)
      std::string registration = "[[maybe_unused]] [[__kpp_startup]] " + isStatic + "void __kpp_test_registered_" + suffix + "() { __kppRegisterTest(&" +
                                 (scope == Scope::Class ? "This::" : "") + "__kpp_test_" + suffix + ", __kpp_text __kpp_text_slot, __kpp_text __kpp_text_slot); }";
      std::vector<Token> head, tail;
      if (!fixtureFrom)
      {
        head = synthesize(isStatic + "void __kpp_test_" + suffix + "()", from);
        tail = synthesize(registration, from, {name, suite});
      }
      else
      {
        std::string cls = "__kpp_fixture_" + suffix;
        auto append = [&](std::vector<Token> more) { head.insert(head.end(), more.begin(), more.end()); };
        auto copy = [&](uint32_t a, uint32_t b) { head.insert(head.end(), toks.begin() + a, toks.begin() + b); };
        append(synthesize("class " + cls + " : public", from));
        copy(fixtureFrom, fixtureTo);
        append(synthesize("{ public: " + cls + "() :", from));
        copy(fixtureFrom, fixtureTo);
        append(synthesize("(", from));
        if (argumentsFrom)
          copy(argumentsFrom, argumentsTo);
        append(synthesize(") {} void __kpp_body()", from));
        tail = synthesize("}; void __kpp_test_" + suffix + "() { __kppRunFixture<" + cls + ">(__kpp_text __kpp_text_slot); } " + registration, from,
                          {tokensText(fixtureFrom, fixtureTo), name, suite});
      }
      spliceAround(from, i, head, tail);
    }

    // The arguments of fail(...) or of a check's message, up to (not past) its ')'.
    std::vector<Expr*> parseTestArguments()
    {
      std::vector<Expr*> arguments;
      if (at(P::RParen))
        return arguments;
      do
        arguments.push_back(parseAssignment());
      while (accept(P::Comma));
      return arguments;
    }

    // `requireThrows<T>(expr)` or `checkThrows<T>(expr)` in a test (design.md 8.7), at pos: rewritten
    // as tokens the parser then reads, `__kppRequireThrows<T>([&]() { (void)(expr); }, "text")`, the
    // runner's, which evaluate expr inside a try (the call located at the original's first token).
    void spliceThrows()
    {
      uint32_t from = pos;
      bool require = atIdent(kwRequireThrows);
      uint32_t i = from + 1;
      int angles = 0;
      for (; i < toks.size() && toks[i].getKind() != TokenKind::End; ++i)
      {
        if (toks[i].is(P::Less))
          ++angles;
        else if (toks[i].is(P::Greater) && --angles == 0)
          break;
        else if (toks[i].is(P::Shr) && (angles -= 2) <= 0)
          break;
        else if (toks[i].is(P::LParen) || toks[i].is(P::LBracket))
          i = closingToken(i);
      }
      uint32_t typeEnd = i;
      if (!toks[typeEnd + 1].is(P::LParen) || toks[typeEnd].is(P::Shr))
        return; // not the form (the parser reports what it reads)
      uint32_t open = typeEnd + 1, close = closingToken(open);
      std::vector<Token> written = synthesize(require ? "__kppRequireThrows<" : "__kppCheckThrows<", from);
      written.insert(written.end(), toks.begin() + from + 2, toks.begin() + typeEnd);
      std::vector<Token> middle = synthesize(">([&]() { (void)(", from);
      written.insert(written.end(), middle.begin(), middle.end());
      written.insert(written.end(), toks.begin() + open + 1, toks.begin() + close);
      std::vector<Token> end = synthesize("); }, __kpp_text __kpp_text_slot)", from, {tokensText(from, close + 1)});
      written.insert(written.end(), end.begin(), end.end());
      toks.erase(toks.begin() + from, toks.begin() + close + 1);
      toks.insert(toks.begin() + from, written.begin(), written.end());
    }

    // `test` before a declaration (design.md 8.7): a function or class compiled only in a --tests
    // build, in which check, require and fail are statements.
    void parseTestDeclaration(Scope scope)
    {
      advance();
      if (!testsEnabled() && !roles)
      {
        while (!at(TokenKind::End))
        {
          if (at(P::LBrace))
          {
            noteSkippedTestWords(pos, closingToken(pos));
            skipBalanced();
            accept(P::Semi);
            return;
          }
          if (accept(P::Semi))
            return;
          if (at(P::LParen) || at(P::LBracket))
            skipBalanced();
          else
            advance();
        }
        return;
      }
      bool savedInTest = inTest;
      inTest = true;
      // (`[[gnu::constructor]] test void prepare()`: until 2026-12-29 the attributes before the word were dropped, silently)
      attributesBeforeTest = true;
      carriedAttributes |= pendingAttributes;
      parseDeclaration(scope);
      inTest = savedInTest;
    }

    // `generate Name { ... }` in a suite (design.md 8.7): Factorio's TEST_GENERATOR. Without --tests it
    // is skipped. With it the parser writes, in tokens it then reads:
    //   class __kpp_generator_S : public __KppGenerator { public: void __kpp_generate() { body } };
    //   void __kpp_generate_S() { __kpp_generator_S generator; generator.__kpp_generate(); }
    //   [[__kpp_startup]] void __kpp_generator_registered_S() { __kppRegisterGenerator(&__kpp_generate_S, "Name", "Suite"); }
    // The runner calls it when it starts; the body's addTest (__KppGenerator's) adds the tests.
    void parseGenerate()
    {
      uint32_t from = pos;
      std::string name(symbols.name(tok(1).id));
      uint32_t open = pos + 2;
      if (roles)
      {
        // Format mode: the body as written, no class around it.
        pos = open;
        bool savedInTest = inTest;
        inTest = true;
        parseBlock();
        inTest = savedInTest;
        return;
      }
      if (!testsEnabled())
      {
        pos = open;
        noteSkippedTestWords(pos, closingToken(pos));
        skipBalanced();
        return;
      }
      if (!currentSuite)
        error("generate adds tests to a suite: it is written in one");
      std::string suffix = testSuffix(name);
      std::string suite = currentSuite ? std::string(symbols.name(currentSuite->name)) : std::string();
      std::vector<Token> head = synthesize("class __kpp_generator_" + suffix + " : public __KppGenerator { public: void __kpp_generate()", from);
      std::vector<Token> tail = synthesize("}; void __kpp_generate_" + suffix + "() { __kpp_generator_" + suffix + " generator; generator.__kpp_generate(); } " +
                                             "[[maybe_unused]] [[__kpp_startup]] void __kpp_generator_registered_" + suffix + "() { __kppRegisterGenerator(&__kpp_generate_" + suffix +
                                             ", __kpp_text __kpp_text_slot, __kpp_text __kpp_text_slot); }",
                                           from, {name, suite});
      spliceAround(from, open, head, tail);
    }

    // `suite Name [depends A, B] [tags t, u] { declarations }` (design.md 8.7) at namespace scope.
    // Without --tests it is skipped. With it, its declarations are those of a namespace
    // `__kpp_suite_Name` (a name no program writes: the suite's name hides nothing), the first a
    // registration the parser writes, run at startup: `[[__kpp_startup]] void __kpp_suite_registered_S() {
    // __kppRegisterSuite("Name", "A,B", "t,u"); }`. The names are recorded (ParsedFile::testSuites) for driver::checkTestSuites.
    void parseSuite()
    {
      uint32_t start = pos;
      advance();
      uint32_t nameToken = pos;
      uint32_t name = tok().id;
      advance();
      ParsedFile::TestSuite suite;
      suite.name = name;
      suite.token = nameToken;
      std::string depends, tags;
      if (atIdent(kwDepends))
        do
        {
          if (atIdent(kwDepends))
            noteWord(pos);
          advance();
          if (!atIdent())
          {
            error("expected a suite's name after depends");
            break;
          }
          suite.depends.push_back({tok().id, pos});
          depends += (depends.empty() ? "" : ",") + std::string(symbols.name(tok().id));
          advance();
        } while (at(P::Comma));
      if (atIdent(kwTags))
        do
        {
          if (atIdent(kwTags))
            noteWord(pos);
          advance();
          if (!atIdent())
          {
            error("expected a tag after tags");
            break;
          }
          tags += (tags.empty() ? "" : ",") + std::string(symbols.name(tok().id));
          advance();
        } while (at(P::Comma));
      if (!at(P::LBrace))
      {
        error("expected '{' to begin the suite");
        recover();
        return;
      }
      if (roles)
      {
        // Format mode: the declarations as written, no namespace or registration.
        advance();
        bool savedInTest = inTest, savedInSuite = inSuite;
        const Decl* savedSuiteParent = suiteParent;
        inTest = inSuite = true;
        suiteParent = currentParent;
        while (!at(P::RBrace) && !at(TokenKind::End))
          parseDeclaration(Scope::Namespace);
        inTest = savedInTest;
        inSuite = savedInSuite;
        suiteParent = savedSuiteParent;
        expect(P::RBrace, "expected '}' to close the suite");
        return;
      }
      if (!testsEnabled())
      {
        noteSkippedTestWords(pos, closingToken(pos));
        skipBalanced();
        return;
      }
      if (currentSuite)
        error("a suite inside a suite");
      std::vector<Token> registration =
        synthesize("[[maybe_unused]] [[__kpp_startup]] void __kpp_suite_registered_" + testSuffix(std::string(symbols.name(name))) +
                     "() { __kppRegisterSuite(__kpp_text __kpp_text_slot, __kpp_text __kpp_text_slot, __kpp_text __kpp_text_slot); }",
                   nameToken, {std::string(symbols.name(name)), depends, tags});
      toks.insert(toks.begin() + pos + 1, registration.begin(), registration.end());
      advance();
      NamespaceDecl* ns = decl<NamespaceDecl>(start);
      NamePart part;
      part.symbol = symbols.intern("__kpp_suite_" + std::string(symbols.name(name)));
      ns->nested.parts = makeSpanOf(std::vector<NamePart>{part});
      ns->name = part.symbol;
      Decl* savedParent = currentParent;
      Access savedAccess = currentAccess;
      currentParent = ns;
      currentAccess = Access::Default;
      ParsedFile::TestSuite* savedSuite = currentSuite;
      currentSuite = &suite;
      size_t mark = scratch.size();
      // Everything declared in a suite is test code (design.md 8.7): check and require are statements.
      bool savedInTest = inTest, savedInSuite = inSuite;
      const Decl* savedSuiteParent = suiteParent;
      inTest = inSuite = true;
      suiteParent = ns;
      while (!at(P::RBrace) && !at(TokenKind::End))
        parseDeclaration(Scope::Namespace);
      inTest = savedInTest;
      inSuite = savedInSuite;
      suiteParent = savedSuiteParent;
      ns->decls = makeSpan<Decl*>(mark);
      currentSuite = savedSuite;
      currentParent = savedParent;
      currentAccess = savedAccess;
      expect(P::RBrace, "expected '}' to close the suite");
      pushDecl(ns);
      out.testSuites.push_back(std::move(suite));
    }

    // The operator== a class declares implicitly when it defaults operator<=> and declares no
    // operator== of its own (C++ [class.compare.default]/5): `bool operator==(const X&) const =
    // default`, with the <=>'s parameters, constness and access, so that a qualified call names it
    // (`super::operator==(other)`) and `a == b` finds it as the member it is. The class's members
    // are scratch[mark..].
    // The members of a class or an enumeration that stands in an `extern "C"` block have kpp's linkage ([dcl.link] 5: C's is
    // ignored for a class's members): a member function has an object, and functions of two classes may have one name. A friend
    // function is no member: its linkage is the one around the class. Until 2026-12-29 a member function was C's function of its
    // name: it knew no object (an error), and the static functions of one name of two classes were one function, which LLVM
    // refused.
    void membersHaveNoCLinkage(Span<Decl*> members)
    {
      if (isC())
        return;
      for (Decl* m : members)
        if (!(m->flags & DF_Friend))
          m->flags &= ~DF_ExternC;
    }
    void implicitEquality(size_t mark)
    {
      FunctionDecl* spaceship = nullptr;
      for (size_t i = mark; i < scratch.size(); ++i)
      {
        if (scratch[i]->kind != NodeKind::FunctionDecl)
          continue;
        auto* f = static_cast<FunctionDecl*>(scratch[i]);
        if (f->name.parts.size() != 1 || f->name.last().special != 2)
          continue;
        if (P(f->name.last().opToken) == P::EqEq)
          return;
        if (P(f->name.last().opToken) == P::Spaceship && (f->flags & DF_Default) && f->templateParams.empty() && !spaceship)
          spaceship = f;
      }
      if (!spaceship)
        return;
      FunctionDecl* eq = decl<FunctionDecl>(spaceship->token);
      eq->flags |= DF_Default | (spaceship->flags & (DF_Const | DF_Constexpr | DF_Friend));
      eq->access = spaceship->access;
      NamePart part;
      part.special = 2;
      part.opToken = uint32_t(P::EqEq);
      eq->name.parts = makeSpanOf(std::vector<NamePart>{part});
      BuiltinType* boolType = node<BuiltinType>(spaceship->token);
      boolType->keyword = Kw::bool_;
      eq->returnType = boolType;
      std::vector<Decl*> params;
      for (Decl* p : spaceship->params)
      {
        auto* from = static_cast<ParamDecl*>(p);
        ParamDecl* copy = decl<ParamDecl>(from->token);
        copy->type = from->type;
        copy->name = from->name;
        copy->parent = eq;
        params.push_back(copy);
      }
      eq->params = makeSpanOf(params);
      pushDecl(eq);
      // (its tokens are the <=>'s: pushDecl ended it at the class's `}`, so that a compile server, which pairs the functions
      // of a file's two versions by their tokens, took a member added after a defaulted <=> for this == changed and built
      // the program from scratch: BodyGraft.cpp, functionsOnly)
      eq->endToken = spaceship->endToken;
    }

    // A kpp class with a base has the member alias `super`, its first listed base, as if it wrote
    // `using super = FirstBase;` (kovarex, 2026-11-10; design.md 23f). Being the class's own member,
    // it hides the super its base has, so super is never the grandparent. Nothing may declare super
    // (the walker's checkNotThis): a class that does keeps its own, the error's, and gets none. Not a
    // pack's expansion (`struct overloaded : Ts...`), whose first base is no one type.
    void implicitSuper(ClassDecl* c, size_t mark)
    {
      if (!isKpp() || c->bases.empty() || c->bases[0].isPack)
        return;
      for (size_t i = mark; i < scratch.size(); ++i)
      {
        Decl* m = static_cast<Decl*>(scratch[i]);
        if (m->kind == NodeKind::UsingAliasDecl && static_cast<UsingAliasDecl*>(m)->name == kwSuper)
          return;
        if (m->kind == NodeKind::VariableDecl)
          if (const QualifiedName& n = static_cast<VariableDecl*>(m)->name; n.parts.size() == 1 && n.last().symbol == kwSuper)
            return;
      }
      UsingAliasDecl* alias = decl<UsingAliasDecl>(c->bases[0].type->token);
      alias->access = Access::Public;
      alias->flags |= DF_Implicit;
      alias->name = kwSuper;
      alias->type = c->bases[0].type;
      pushDecl(alias);
      // (its token is its base's: pushDecl ended it at the class's `}`, so that a compile server, which maps a kept node's tokens
      // to their places in a file's new version, found the token before that `}` gone once the class's last member was taken out,
      // and built the program from scratch: BodyGraft.cpp, remapKeptFile)
      alias->endToken = alias->token + 1;
    }

    bool parseClassOrElaborated(Scope scope, uint32_t flags, TemplateHeader templ)
    {
      if (at(Kw::union_) && at(Kw::enum_, 1))
        return parseTypedUnion(flags, templ);
      uint32_t start = pos;
      uint32_t save = pos;
      // A const read before the keyword: the declarators' after a definition; the type's, when
      // this is no definition and the caller parses the type again.
      bool constDeclarators = std::exchange(pendingConst, false);
      bool volatileDeclarators = std::exchange(pendingVolatile, false); // (`volatile static struct { ... } s;`, as const)
      // GCC's attributes before the keyword are the declaration's, its declarators': `__attribute__((aligned(16))) struct S
      // { ... } s;` aligns s, not S, and `__attribute__((packed)) struct I { int x; } in;` in a struct packs the member in,
      // not I, as clang does (alignas and __declspec(align) there stay the class's, MSVC's reading). After the keyword, or
      // after the closing brace, they are the class's.
      Expr* alignmentBefore = pendingAlignment;
      Expr* gnuAlignmentBefore = pendingGnuAlignment;
      bool gnuPackedBefore = pendingGnuPacked;
      Expr* declaratorAlignment = gnuAlignmentBefore && gnuAlignmentBefore == alignmentBefore ? alignmentBefore : nullptr;
      auto notADefinition = [&]()
      {
        restore(save);
        pendingConst = constDeclarators;
        pendingVolatile = volatileDeclarators;
        pendingAlignment = alignmentBefore; // (the declaration's, as before the keyword)
        pendingGnuAlignment = gnuAlignmentBefore;
        pendingGnuPacked = gnuPackedBefore;
        return false;
      };
      Kw keyword = Kw(tok().id);
      // `class SurfaceIndex : explicit u32 { members };`: an explicit type with members (design.md 33), no class.
      if (isKpp() && keyword == Kw::class_ && atIdent(1) && at(P::Colon, 2) && at(Kw::explicit_, 3))
      {
        if (templ.present)
          error("an explicit type is no template: `template<...> class X : explicit T` is not supported (design.md 33)");
        advance();
        uint32_t name = tok().id;
        advance();
        advance();
        uint16_t attributes = uint16_t(pendingAttributes & (ATTR_NoDiscard | ATTR_Deprecated));
        parseExplicitType(start, name, attributes, true);
        return true;
      }
      pendingGnuPacked = false;
      pendingGnuAlignment = nullptr;
      advance();
      skipAttributes();
      // (and a name in capitals between the keyword and the name of a class whose bases or `final` follow it: OpenTTD's
      // `struct EMPTY_BASES PoolID : PoolIDBase`, stdafx.h's EMPTY_BASES being MSVC's __declspec(empty_bases) or nothing)
      // (not the name of a class that is final, `class C4 final : public C1`)
      if (!skipMacroSpecifier() && !isC() && !isKpp() && atMacroName() && atIdent(1) && spelling(1) != "final" &&
          (at(P::Colon, 2) || (atIdent(2) && spelling(2) == "final")))
        advance();
      // (and every other macro of specifier words before the name, abseil's `class ABSL_LOCKABLE ABSL_ATTRIBUTE_WARN_UNUSED
      // SpinLock {`, whose body was not read: the second was taken for the name)
      while (!isC() && !isKpp() && atSpecifierMacro() && atIdent(1) && spelling(1) != "final")
        skipSpecifierMacro();
      ClassDecl* c = decl<ClassDecl>(start);
      c->keyword = keyword;
      c->flags |= flags;
      if (pendingFlagsAt == start)
      {
        c->flagBits = makeSpanOf(pendingFlags);
        pendingFlagsAt = UINT32_MAX;
      }
      c->alignment = pendingAlignment != declaratorAlignment ? pendingAlignment : nullptr;
      pendingAlignment = nullptr;
      c->pack = pendingPack;
      pendingPack = 0;
      if (pendingPackAt != UINT32_MAX && (pendingAttributes & ATTR_Packed))
        errorAt(pendingPackAt, "a class both [[packed]] and [[packed(N)]]: write one");
      pendingPackAt = UINT32_MAX;
      c->attributes |= pendingAttributes & (ATTR_Packed | ATTR_NoDiscard | ATTR_Deprecated | ATTR_ForeignVtable); // `struct [[packed]] Tile`, `[[packed]] struct Tile`
      if (std::exchange(pendingGnuPacked, false))
      {
        c->attributes |= ATTR_Packed; // `struct __attribute__((packed)) Header`
        c->gnuPacked = true;
      }
      pendingGnuAlignment = nullptr;
      noteDeprecation(c);
      setTemplateParams(c, templ.params);
      c->isTemplate = templ.present;
      c->requiresClause = templ.requiresClause;
      adoptRequiresParams(c->requiresClause, c);
      if (templ.present && templ.params.empty())
        c->flags |= DF_Specialization;
      if (atIdent() || at(P::ColonColon))
      {
        if (!parseQualifiedName(c->name, true, false))
          return notADefinition();
      }
      uint32_t afterName = pos;
      skipAttributes();
      if (pendingGnuPacked || pendingGnuAlignment)
        errorAt(afterName, "GCC's attributes on a class go after its keyword or its closing brace, not after its name (C's and C++'s rule)");
      pendingGnuPacked = false;
      pendingGnuAlignment = nullptr;
      if (templ.present && !c->name.empty() && c->name.last().hasTemplateArgs)
        c->flags |= DF_Specialization; // `template<typename T> struct Describe<T*>`: a partial specialisation
      numberType(c, c->name.empty());
      if ((!c->templateParams.empty() || (c->flags & DF_Specialization)) && c->name.parts.size() == 1)
      {
        // A class template declared in a class template: its instances are made with the enclosing
        // template's arguments, then its own (ClassDecl::instanceParams). So is a partial specialization of
        // one declared there (`template<typename T> struct Impl<T, false>` in Outer<R>), whose own are its
        // parameters: its members may name R. (Until 2026-11-30 none was made: GlobalScope::Impl::typeOfTypeDecl.)
        // And an explicit one (`template<> struct Impl<i32>`), which has none of its own (until 2026-12-28 its R was
        // not known).
        Span<Decl*> enclosing;
        for (Decl* p = c->parent; p && (p->kind == NodeKind::ClassDecl || p->kind == NodeKind::EnumDecl) && enclosing.empty(); p = p->parent)
          enclosing = p->kind == NodeKind::ClassDecl && !static_cast<ClassDecl*>(p)->instanceParams.empty() ? static_cast<ClassDecl*>(p)->instanceParams
                                                                                                             : p->templateParams;
        if (!enclosing.empty())
        {
          std::vector<Decl*> all(enclosing.begin(), enclosing.end());
          all.insert(all.end(), c->templateParams.begin(), c->templateParams.end());
          c->instanceParams = makeSpanOf(all);
        }
      }
      if (atIdent() && spelling() == "final")
      {
        advance();
        c->isFinal = true;
      }
      if (atIdent(kwClassConst))
      {
        noteWord(pos);
        advance();
        c->isClassConst = true;
      }
      if (at(P::Semi))
      {
        advance();
        pushDecl(c);
        return true;
      }
      if (!at(P::LBrace) && !at(P::Colon))
        return notADefinition(); // an elaborated type specifier used in a declaration
      if (accept(P::Colon))
      {
        std::vector<ClassDecl::Base> bases;
        for (;;)
        {
          ClassDecl::Base base{};
          base.access = Access::Default;
          for (;;)
          {
            if (keyword == Kw::struct_ && !isC() && (at(Kw::private_) || at(Kw::protected_)))
              out.structRule.push_back({pos, "a struct's bases are all public (a struct is a public value type, design.md \"struct and class\"): make it a class"});
            if (accept(Kw::virtual_)) base.isVirtual = true;
            else if (accept(Kw::public_)) base.access = Access::Public;
            else if (accept(Kw::private_))
            {
              base.access = Access::Private;
              // (an audience is a name's: a base's access is C++'s)
              if (isKpp() && at(P::LParen) && audienceEnd(0))
              {
                out.diagnostics.push_back({pos, "a base is public, protected or private: an audience, private(...), is a "
                                                "declaration's (design.md 15)"});
                uint16_t list = 0;
                readAudience(list);
              }
            }
            else if (accept(Kw::protected_)) base.access = Access::Protected;
            else break;
          }
          uint32_t baseStart = pos;
          base.type = parseType();
          if (!base.type)
          {
            error("expected base class");
            return true;
          }
          qualifyThroughThis(base.type, baseStart);
          base.isPack = accept(P::Ellipsis);
          if (base.isPack)
          {
            // `struct Many : Leaf<A>...`, `struct overloaded : Ts...`: the expansion of the pattern, a
            // base per element ([temp.variadic] 5), as a template argument's `Args...` is.
            PackType* pack = node<PackType>(base.type->token);
            pack->pattern = base.type;
            base.type = pack;
          }
          bases.push_back(base);
          if (!accept(P::Comma))
            break;
        }
        c->bases = makeSpanOf(bases);
      }
      if (!expect(P::LBrace, "expected '{' in class"))
        return true;
      c->isDefinition = true;
      Decl* savedParent = currentParent;
      Access savedAccess = currentAccess;
      LabelAudience savedAudience = std::exchange(currentAudience, LabelAudience()); // (a label's audience is its class's)
      uint32_t savedClassName = currentClassName;
      // (its member functions have their own object, in a function of an enumeration too. Until 2026-12-24 `this` in them was read there as
      // the enumeration's, the value: `sizeof(this)` was a pointer's, SILENT, and `this.n` "a member access on a non-class object": spec
      // classes/this_in_a_class_declared_in_an_enumeration_s_function)
      const int savedEnumBodies = std::exchange(enumBodies, 0);
      currentParent = c;
      currentAccess = keyword == Kw::class_ ? Access::Private : Access::Public;
      currentClassName = c->name.empty() ? UINT32_MAX : c->name.last().symbol;
      size_t mark = scratch.size();
      size_t savedMembersMark = classMembersMark;
      classMembersMark = mark;
      size_t errorsBefore = allErrors.size();
      while (!at(P::RBrace) && !at(TokenKind::End))
        parseDeclaration(Scope::Class);
      classMembersMark = savedMembersMark;
      // An imported C struct or union whose body had an error lost what the parser skipped (a member
      // in a construct it does not read): its layout would silently be another than C's, so a use
      // that needs it is an error (ClassDecl::importError). A pointer to it is still a pointer.
      if (isC() && allErrors.size() > errorsBefore)
      {
        const Diagnostic& first = allErrors[errorsBefore];
        c->importError = first.message;
        if (first.token < toks.size())
          c->importErrorAt = symbols.intern(std::string(spelling(toks[first.token])));
      }
      implicitEquality(mark);
      implicitSuper(c, mark);
      c->members = makeSpan<Decl*>(mark);
      membersHaveNoCLinkage(c->members);
      checkWhenClash(c);
      checkMembersDeclaredOnce(c);
      // A friend function defined in its class (a hidden friend) takes no object: a static member,
      // which only argument-dependent lookup finds (the resolver's hiddenFriends). A defaulted
      // friend comparison (`friend bool operator==(const C&, const C&) = default;`) compares as
      // the defaulted member does: it is that member (`bool operator==(const C&) const = default;`).
      for (Decl* m : c->members)
      {
        if (m->kind != NodeKind::FunctionDecl || !(m->flags & DF_Friend))
          continue;
        auto* f = static_cast<FunctionDecl*>(m);
        if (f->name.parts.size() != 1)
          continue;
        if (f->body)
          f->flags |= DF_Static;
        else if ((f->flags & DF_Default) && f->name.last().special == 2 && f->params.size() == 2)
        {
          f->flags = (f->flags & ~DF_Friend) | DF_Const;
          f->params = Span<Decl*>{f->params.data + 1, 1};
        }
      }
      // A class's own allocation and deallocation functions are static members whether or not they
      // say so ([class.free] 1, 4): `void* operator new(size_t)` takes no object.
      for (Decl* m : c->members)
        if (m->kind == NodeKind::FunctionDecl && !(m->flags & DF_Friend))
        {
          auto* f = static_cast<FunctionDecl*>(m);
          std::string_view name = f->name.last().special == 0 ? symbols.name(f->name.last().symbol) : std::string_view();
          if (name == "operator new" || name == "operator delete" || name == "operator new[]" || name == "operator delete[]")
            f->flags |= DF_Static;
        }
      if (keyword == Kw::struct_ && !isC())
        for (Decl* m : c->members)
          if (m->kind == NodeKind::FunctionDecl && (m->flags & (DF_Virtual | DF_Override | DF_Final | DF_Pure)) && !(m->flags & DF_Friend))
            out.structRule.push_back({m->token, "a struct has no virtual functions (a struct is a public value type, design.md \"struct and class\"): make it a class"});
      currentParent = savedParent;
      currentAccess = savedAccess;
      currentAudience = savedAudience;
      currentClassName = savedClassName;
      enumBodies = savedEnumBodies;
      expect(P::RBrace, "expected '}' to close class");
      // GCC's attributes after the closing brace are the class's, as after its keyword: `struct S { ... }
      // __attribute__((packed));` (curl's smb.h's `} PACK;`, glibc's epoll_event), `} __attribute__((aligned(16)));`,
      // `typedef struct { ... } __attribute__((packed)) T;`. The declarators after them have their declaration's alignment
      // (GCC's before the keyword), not one a data member left (an alignas there stays theirs, as before).
      pendingAlignment = declaratorAlignment;
      pendingGnuPacked = false;
      pendingGnuAlignment = nullptr;
      pendingGnuMode = false;
      skipAttributes();
      if (std::exchange(pendingGnuPacked, false))
      {
        c->attributes |= ATTR_Packed;
        c->gnuPacked = true;
      }
      if (Expr* aligned = std::exchange(pendingGnuAlignment, nullptr))
      {
        if (c->alignment)
        {
          // (GCC takes the larger; C's import ignores its parse's errors, so a use that needs the layout is one there)
          errorAt(pos, "a class with two alignments, an aligned attribute after its closing brace and another before: write one");
          if (isC())
            c->importError = "two alignments, an aligned attribute after its closing brace and another before";
        }
        c->alignment = aligned;
        pendingAlignment = declaratorAlignment;
      }
      pendingGnuAlignment = gnuAlignmentBefore;
      pendingGnuPacked = gnuPackedBefore;
      pushDecl(c);
      // An anonymous union (or struct) in a function or a namespace, `union { int a; char b; };`:
      // an object of it, hidden, and each member's name a reference to that member of it, so that
      // `a = 65;` writes the union and b reads it, as C++ has the names (until 2026-11-06 they
      // were undeclared; a class's anonymous union is the class's own members already).
      if (at(P::Semi) && c->name.empty() && (scope == Scope::Local || scope == Scope::Namespace) && isKpp())
      {
        NamePart part;
        part.symbol = symbols.intern(anonymousName("__anon", c));
        c->name.parts = makeSpanOf(std::vector<NamePart>{part});
        NamedType* selfType = node<NamedType>(start);
        selfType->name = c->name;
        VariableDecl* object = decl<VariableDecl>(start);
        object->type = selfType;
        NamePart objectPart;
        objectPart.symbol = symbols.intern(anonymousName("__anonobject", c));
        object->name.parts = makeSpanOf(std::vector<NamePart>{objectPart});
        object->flags |= flags;
        pushDecl(object);
        auto alias = [&](auto& self, ClassDecl* cls) -> void
        {
          for (Decl* m : cls->members)
          {
            if (m->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(m)->name.empty())
            {
              self(self, static_cast<ClassDecl*>(m)); // (a nested anonymous struct's members are the union's)
              continue;
            }
            if (m->kind != NodeKind::VariableDecl || (m->flags & (DF_Static | DF_Typedef)))
              continue;
            auto* field = static_cast<VariableDecl*>(m);
            if (field->bitfield)
            {
              error("a bit-field of an anonymous union outside a class is not supported yet");
              continue;
            }
            NameExpr* base = node<NameExpr>(m->token);
            base->name = object->name;
            MemberExpr* access = node<MemberExpr>(m->token);
            access->base = base;
            access->member = field->name;
            access->op = P::Dot;
            LRefType* ref = node<LRefType>(m->token);
            ref->referenced = field->type;
            VariableDecl* name = decl<VariableDecl>(m->token);
            name->type = ref;
            name->name = field->name;
            name->init = access;
            name->flags |= flags & DF_Static;
            pushDecl(name);
          }
        };
        alias(alias, c);
      }
      // Declarators after the body: `struct { ... } x, *y;`
      if (!at(P::Semi))
      {
        parseDeclSpecifiers(flags);
        bool synthetic = false;
        if (c->name.empty())
        {
          // `struct { ... } x;`: the class needs a name for x's type to refer to.
          NamePart part;
          part.symbol = symbols.intern(anonymousName("__anon", c));
          c->name.parts = makeSpanOf(std::vector<NamePart>{part});
          synthetic = true;
        }
        NamedType* selfType = node<NamedType>(start);
        selfType->name = c->name;
        Type* declaredType = selfType;
        if (constDeclarators || volatileDeclarators)
        {
          ConstType* constType = node<ConstType>(start);
          constType->inner = selfType;
          constType->isConst = constDeclarators;
          constType->isVolatile = volatileDeclarators;
          declaredType = constType;
        }
        for (;;)
        {
          Declarator d;
          d.type = declaredType;
          parseDeclarator(d, scope);
          if (inRecovery)
            return true;
          if ((flags & DF_Typedef) && (pendingGnuAlignment || d.gnuAlignment))
          {
            // (in C, a plain name of the struct itself: a class of its name derived from the struct; one alignment)
            if (isC() && c->keyword == Kw::struct_ && d.type == selfType && d.name.parts.size() == 1 && !namesCBool(d.name) &&
                !(pendingGnuAlignment && d.gnuAlignment))
              alignedTypedefOfItsStruct(selfType, d, d.gnuAlignment ? d.gnuAlignment : pendingGnuAlignment, start);
            else
              alignedTypedef(); // (pushDecl's rule)
            if (!accept(P::Comma))
              break;
            continue;
          }
          if ((flags & DF_Typedef) && synthetic && d.type == selfType && d.name.parts.size() == 1 && !namesCBool(d.name))
          {
            // `typedef struct { ... } Name;`: the class itself takes the name, the first one; any
            // later plain name is a typedef of it (windns.h's `} DNS_KEY_DATA, *PDNS_KEY_DATA,
            // DNS_DNSKEY_DATA, *PDNS_DNSKEY_DATA;`, which renamed the class to its last name).
            c->name = d.name;
            selfType->name = d.name;
            synthetic = false;
            if (isC())
              cTypedefNames.insert(d.name.parts[0].symbol); // a type name, as a typedef's
            if (!accept(P::Comma))
              break;
            continue;
          }
          // (a function whose return type the declaration defines, `static struct point { int x, y; } make(void) { ... }`:
          // C's, as after an enum's body)
          if (d.isFunction && !(flags & DF_Typedef) && dialect != Dialect::KppSource && (at(P::LBrace) || at(P::Semi)))
          {
            finishFunction(start, d.type, d, flags, templ, scope);
            return true;
          }
          VariableDecl* v = decl<VariableDecl>(start);
          v->type = d.type;
          v->name = d.name;
          takeDeclaratorAttributes(v, d);
          v->flags |= flags | d.flags;
          numberLocal(v, scope);
          parseInitializer(v);
          pushDecl(v);
          if (!accept(P::Comma))
            break;
        }
      }
      expect(P::Semi, "expected ';' after class");
      return true;
    }

    bool parseEnumOrElaborated(Scope scope, uint32_t flags, TemplateHeader templ)
    {
      uint32_t start = pos;
      uint32_t save = pos;
      // `const enum class Type { Entity, Tile } type;`: the const is the declarators' after a
      // definition; the type's, when this is no definition and the caller parses the type again.
      bool constDeclarators = std::exchange(pendingConst, false);
      bool volatileDeclarators = std::exchange(pendingVolatile, false); // (`volatile static struct { ... } s;`, as const)
      // (GCC's attributes before the keyword are its declarators', as before a class's: parseClassOrElaborated)
      Expr* alignmentBefore = pendingAlignment;
      Expr* gnuAlignmentBefore = pendingGnuAlignment;
      bool gnuPackedBefore = pendingGnuPacked;
      auto restore = [&](uint32_t to)
      {
        this->restore(to);
        pendingConst = constDeclarators;
        pendingVolatile = volatileDeclarators;
        pendingAlignment = alignmentBefore;
        pendingGnuAlignment = gnuAlignmentBefore;
        pendingGnuPacked = gnuPackedBefore;
      };
      advance();
      EnumDecl* e = decl<EnumDecl>(start);
      e->flags |= flags;
      setTemplateParams(e, templ.params);
      if (accept(Kw::class_) || accept(Kw::struct_))
        e->isClass = true;
      pendingGnuAlignment = nullptr;
      pendingGnuPacked = false;
      skipAttributes();
      bool gnuLayout = false; // (GCC's packed or aligned on the enum: below)
      if (std::exchange(pendingGnuPacked, false) || std::exchange(pendingGnuAlignment, nullptr))
      {
        errorAt(pos, "an enum with GCC's packed or aligned attribute (its smallest integer type, an alignment of its own) is not supported");
        pendingAlignment = alignmentBefore;
        gnuLayout = true;
      }
      e->attributes |= pendingAttributes & (ATTR_NoDiscard | ATTR_Deprecated | ATTR_C); // `enum class [[nodiscard]] Status`, `[[c]] enum Mode`
      if ((e->attributes & ATTR_C) && e->isClass)
        error("[[c]] gives an enum C's rules, which an enum class does not have: write `[[c]] enum` or drop [[c]] (design.md 8.4)");
      noteDeprecation(e);
      skipMacroSpecifier();
      if (atIdent() || at(P::ColonColon))
      {
        if (!parseQualifiedName(e->name, true, false))
        {
          restore(save);
          return false;
        }
      }
      numberType(e, e->name.empty());
      if (accept(P::Colon))
      {
        e->underlying = parseType();
        if (!e->underlying)
        {
          error("expected underlying type");
          return true;
        }
      }
      if (at(P::Semi))
      {
        advance();
        pushDecl(e);
        return true;
      }
      if (!at(P::LBrace))
      {
        restore(save);
        return false;
      }
      advance();
      e->isDefinition = true;
      Decl* savedParent = currentParent;
      currentParent = e;
      std::vector<Decl*> enumerators;
      size_t mark = scratch.size();
      while (!at(P::RBrace) && !at(TokenKind::End))
      {
        skipAttributes();
        if (at(P::LBrace))
        {
          // kpp enum: the values in their own block, then members.
          e->isKpp = true;
          advance();
          while (!at(P::RBrace) && !at(TokenKind::End))
          {
            skipAttributes();
            skipPrivateEnumerator();
            if (!atIdent())
            {
              error("expected an enumerator");
              break;
            }
            EnumeratorDecl* en = decl<EnumeratorDecl>(pos);
            en->name = tok().id;
            advance();
            if (accept(P::Assign))
              en->value = parseAssignmentNoBrace();
            enumerators.push_back(en);
            if (!accept(P::Comma))
              break;
          }
          expect(P::RBrace, "expected '}' after the enumerators");
          continue;
        }
        if (at(Kw::private_) && atIdent(1) && (at(P::Comma, 2) || at(P::RBrace, 2) || at(P::Assign, 2) || at(P::LBracket, 2)))
          skipPrivateEnumerator();
        if (atIdent() && (at(P::Comma, 1) || at(P::RBrace, 1) || at(P::Assign, 1) || at(P::LBracket, 1)))
        {
          EnumeratorDecl* en = decl<EnumeratorDecl>(pos);
          en->name = tok().id;
          advance();
          skipAttributes();
          if (accept(P::Assign))
            en->value = parseAssignmentNoBrace();
          enumerators.push_back(en);
          if (!accept(P::Comma))
            break;
          continue;
        }
        // Enumerators an object-like macro writes, in C and C++: a name in capitals before another enumerator, which no
        // enumerator is (libpng's `typedef enum { PNG_KNOWN_CHUNKS PNG_INDEX_unknown } png_index;`, whose X macro writes
        // `PNG_INDEX_IHDR = (0),` ...).
        if (!isKpp() && atMacroName() && atIdent(1) && spelling(1) != "__attribute__" && spelling(1) != "__declspec")
        {
          MacroDecl* m = decl<MacroDecl>(pos);
          m->name = tok().id;
          advance();
          m->endToken = pos;
          enumerators.push_back(m);
          continue;
        }
        if (atMacroName() && at(P::LParen, 1))
        {
          // Enumerators generated by a macro.
          macroUseInKpp(pos, "kpp has no macros (design.md 7): a call is no enumerator");
          MacroDecl* m = decl<MacroDecl>(pos);
          m->name = tok().id;
          advance();
          skipBalanced();
          m->endToken = pos;
          enumerators.push_back(m);
          accept(P::Comma);
          continue;
        }
        if (accept(P::Semi))
          continue;
        // kpp: member declarations inside an enum.
        ++enumBodies; // (an enum's methods have `this` as the value already)
        parseDeclaration(Scope::Enum);
        --enumBodies;
        if (inRecovery)
          break;
      }
      // An `enum class` of kpp source written as C++ writes it (`enum class BuildMode : u8 { Normal, Forced };`) is a kpp
      // enum as one with the values' brace block is: the block only makes room for members after the values (kovarex,
      // 2026-11-21: "The C++ style should be equivalent, it is basically the same kind of enum, just without extra
      // brackets"). Not one whose enumerators a macro writes, and not C's or an imported header's.
      if (!e->isKpp && e->isClass && isKpp() && std::none_of(enumerators.begin(), enumerators.end(), [](Decl* d) { return d->kind == NodeKind::MacroDecl; }))
        e->isKpp = true;
      // `template<class X> E checkValid() const`: the value, or a throw of X with one message when it is no enumerator
      // (kovarex, 2026-11-21: "The pattern of throwing when it is not valid is very often repeated, with the message always
      // specified in its own way"), written for every enum that has isValid() and read as its member; one the enum
      // declares replaces it.
      // (Not one the parser writes itself, a flags declaration's __KppBit: its problems are reported at tokens counted before
      // the tokens inserted here.)
      bool written = !e->name.empty() && e->name.last().symbol != UINT32_MAX && symbols.name(e->name.last().symbol).substr(0, 5) == "__Kpp";
      if ((e->isKpp || e->isClass) && isKpp() && at(P::RBrace) && !written && !declaresMember(mark, kwCheckValid))
      {
        insertCheckValid(start);
        while (!at(P::RBrace) && !at(TokenKind::End))
        {
          ++enumBodies;
          parseDeclaration(Scope::Enum);
          --enumBodies;
          if (inRecovery)
            break;
        }
      }
      if (isKpp())
        enumDataMembersAreErrors(mark);
      if (e->isClass) // (an unscoped one's enumerators are its scope's names: checked with them)
        checkEnumeratorsDeclaredOnce(enumerators, e->name.empty() || e->name.last().symbol == UINT32_MAX ? std::string_view("this enumeration")
                                                                                                      : symbols.name(e->name.last().symbol));
      if (e->isKpp)
        addEnumBuiltins(e, start, mark);
      if (e->isKpp || e->isClass)
        addEnumIsValid(e, start, mark);
      e->members = makeSpan<Decl*>(mark);
      membersHaveNoCLinkage(e->members);
      e->enumerators = makeSpanOf(enumerators);
      currentParent = savedParent;
      expect(P::RBrace, "expected '}' to close enum");
      {
        // (GCC's attributes after the closing brace are the enum's, as after its keyword; the declarators after them have
        // their declaration's, from before the keyword, not one a member left)
        pendingAlignment = alignmentBefore;
        pendingGnuPacked = false;
        pendingGnuAlignment = nullptr;
        pendingGnuMode = false;
        skipAttributes();
        if (std::exchange(pendingGnuPacked, false) || std::exchange(pendingGnuAlignment, nullptr))
        {
          errorAt(pos, "an enum with GCC's packed or aligned attribute (its smallest integer type, an alignment of its own) is not supported");
          pendingAlignment = alignmentBefore;
          gnuLayout = true;
        }
        pendingGnuAlignment = gnuAlignmentBefore;
        pendingGnuPacked = gnuPackedBefore;
      }
      if (gnuLayout && isC())
      {
        // C's import ignores its parse's errors: the enum is left out, its enumerators and the declarators after it
        // too (linux/usb/ch11.h's `enum hub_led_mode { ... } __attribute__ ((packed));`), so that a use is an error
        // (a struct member's is its struct's, ClassDecl::importError), never one of int's size.
        while (!at(P::Semi) && !at(TokenKind::End))
        {
          if (at(P::LParen) || at(P::LBracket) || at(P::LBrace))
            skipBalanced();
          else
            advance();
        }
        expect(P::Semi, "expected ';' after enum");
        return true;
      }
      pushDecl(e);
      if (!at(P::Semi))
      {
        bool synthetic = false;
        if (e->name.empty())
        {
          // `enum { ... } x;`: the enum needs a name for x's type to refer to (as for classes).
          NamePart part;
          part.symbol = symbols.intern(anonymousName("__anon", e));
          e->name.parts = makeSpanOf(std::vector<NamePart>{part});
          synthetic = true;
        }
        NamedType* selfType = node<NamedType>(start);
        selfType->name = e->name;
        Type* declaratorType = selfType;
        if (constDeclarators || volatileDeclarators)
        {
          ConstType* c = node<ConstType>(start);
          c->inner = selfType;
          c->isConst = constDeclarators;
          c->isVolatile = volatileDeclarators;
          declaratorType = c;
        }
        for (;;)
        {
          Declarator d;
          d.type = declaratorType;
          parseDeclarator(d, scope);
          if (inRecovery)
            return true;
          if ((flags & DF_Typedef) && (pendingGnuAlignment || d.gnuAlignment))
          {
            alignedTypedef(); // (pushDecl's rule)
            if (!accept(P::Comma))
              break;
            continue;
          }
          if ((flags & DF_Typedef) && synthetic && d.type == selfType && d.name.parts.size() == 1 && !namesCBool(d.name))
          {
            // `typedef enum { ... } Name;` (C headers: curl's CURLcode): the enum itself takes the name.
            e->name = d.name;
            selfType->name = d.name;
            if (!accept(P::Comma))
              break;
            continue;
          }
          // C's function whose return type its declaration defines (curl's content_encoding.c: `static enum { GZIP_OK,
          // GZIP_BAD, GZIP_UNDERFLOW } check_gzip_header(...) { ... }`), which C++ does not allow: in C and C++ input a
          // function, as the declarator says, its body or `;` ending the declaration (the converter writes the type's
          // definition before it); kpp source keeps C++'s rule.
          if (d.isFunction && !(flags & DF_Typedef) && dialect != Dialect::KppSource && (at(P::LBrace) || at(P::Semi)))
          {
            finishFunction(start, d.type, d, flags, templ, scope);
            return true;
          }
          VariableDecl* v = decl<VariableDecl>(start);
          v->type = d.type;
          v->name = d.name;
          takeDeclaratorAttributes(v, d);
          v->flags |= flags | d.flags;
          numberLocal(v, scope);
          parseInitializer(v);
          pushDecl(v);
          if (!accept(P::Comma))
            break;
        }
      }
      expect(P::Semi, "expected ';' after enum");
      return true;
    }

    // --- statements ---

    Stmt* parseBlock()
    {
      uint32_t start = pos;
      BlockStmt* b = node<BlockStmt>(start);
      // A test's body, which spliceAround wrote a function around: check and require are statements.
      bool savedInTest = inTest;
      if (!testBodies.empty() && testBodies.erase(pos) > 0)
        inTest = true;
      const uint32_t before = forConstexprs;
      Stmt* block = parseBlockAfter(b);
      b->noForConstexpr = forConstexprs == before;
      inTest = savedInTest;
      return block;
    }

    // Whether a statement always leaves, by the statements alone (as Walker::checkCaseEnds judges a case's end).
    static bool alwaysLeaves(const Stmt* s)
    {
      if (!s)
        return false;
      switch (s->kind)
      {
        case NodeKind::ReturnStmt: case NodeKind::BreakStmt: case NodeKind::ContinueStmt: case NodeKind::GotoStmt:
          return true;
        case NodeKind::ExprStmt:
          return static_cast<const ExprStmt*>(s)->expr && static_cast<const ExprStmt*>(s)->expr->kind == NodeKind::ThrowExpr;
        case NodeKind::BlockStmt:
        {
          auto* b = static_cast<const BlockStmt*>(s);
          return !b->stmts.empty() && alwaysLeaves(b->stmts[b->stmts.size() - 1]);
        }
        case NodeKind::IfStmt:
        {
          auto* i = static_cast<const IfStmt*>(s);
          return i->else_ && alwaysLeaves(i->then) && alwaysLeaves(i->else_);
        }
        default:
          return false;
      }
    }

    // An `if constexpr` (an `else if constexpr` chain) of which every branch but one always leaves makes the
    // statements after it in its block, up to a case label, that branch's continuation: its implicit else (kovarex,
    // 2026-11-21, design.md 7.4). The instances that take a leaving branch discard them, so neither check nor
    // instantiate them; the others run them as before. The statements of scratch from mark, end the block's `}`.
    void implicitElses(size_t mark, uint32_t end)
    {
      std::vector<Stmt*> stmts;
      for (size_t i = mark; i < scratch.size(); ++i)
        stmts.push_back(static_cast<Stmt*>(scratch[i]));
      bool changed = false;
      uint32_t segmentEnd = end;    // the token the statements after an if end before
      size_t segmentLast = stmts.size(); // their index's end
      for (size_t i = stmts.size(); i-- > 0;)
      {
        Stmt* s = stmts[i];
        if (s->kind == NodeKind::CaseStmt || s->kind == NodeKind::DefaultStmt)
        {
          segmentEnd = s->token;
          segmentLast = i;
          continue;
        }
        if (s->kind != NodeKind::IfStmt || !static_cast<IfStmt*>(s)->isConstexpr || i + 1 >= segmentLast)
          continue;
        // The chain's branches; the missing final else is a branch that does not leave.
        Stmt** open = nullptr; // where the one branch that does not leave is
        int notLeaving = 0;
        bool allConstexpr = true;
        IfStmt* link = static_cast<IfStmt*>(s);
        for (;;)
        {
          allConstexpr &= link->isConstexpr && !link->ifConsteval;
          if (!alwaysLeaves(link->then))
            ++notLeaving, open = &link->then;
          if (link->else_ && link->else_->kind == NodeKind::IfStmt)
          {
            link = static_cast<IfStmt*>(link->else_);
            continue;
          }
          if (!alwaysLeaves(link->else_))
            ++notLeaving, open = &link->else_;
          break;
        }
        if (!allConstexpr || notLeaving != 1)
          continue;
        // A `fallthrough;` ending the statements before a case label stays the group's last statement, which the open
        // branch's instances reach and run on into the next case, as C++'s run on without it: the converter writes it
        // after VerseGrammar's `case '\\': if constexpr (...) { ... return S34(); }` (until 2026-12-02 it was the
        // implicit else's, "fallthrough; is the last statement of a case ...: not inside another statement").
        size_t restLast = segmentLast;
        if (restLast < stmts.size() && stmts[restLast - 1]->kind == NodeKind::FallthroughStmt)
          --restLast;
        if (i + 1 >= restLast)
          continue;
        BlockStmt* rest = node<BlockStmt>(*open ? (*open)->token : stmts[i + 1]->token);
        rest->implicitElse = true;
        rest->endToken = restLast < segmentLast ? stmts[restLast]->token : segmentEnd;
        std::vector<Stmt*> body;
        if (*open)
          body.push_back(*open);
        body.insert(body.end(), stmts.begin() + i + 1, stmts.begin() + restLast);
        for (size_t k = i + 1; k < restLast; ++k)
          forEachNode(stmts[k], [&](Node* n)
          {
            if (n->kind == NodeKind::LabelStmt)
              errorAt(n->token, "a label after an `if constexpr` whose branch always leaves: the statements after it are its "
                                "implicit else (design.md 7.4), which a goto from before it may not enter; write the else");
          });
        rest->stmts = makeSpanOf(body);
        *open = rest;
        stmts.erase(stmts.begin() + i + 1, stmts.begin() + restLast);
        segmentLast = i + 1 + (segmentLast - restLast);
        changed = true;
      }
      if (!changed)
        return;
      scratch.resize(mark);
      for (Stmt* s : stmts)
        scratch.push_back(s);
    }

    // Each using-declaration of a block, whose statements are the scratch's from mark, with the one of its last name before
    // it there (UsingNameDecl::besideInBlock).
    void linkUsingDeclarations(size_t mark)
    {
      std::vector<UsingNameDecl*> declared;
      auto sameName = [](const NamePart& a, const NamePart& b)
      { return a.special == b.special && (a.special == 2 ? a.opToken == b.opToken : a.symbol == b.symbol); };
      size_t head = SIZE_MAX;               // (a switch's: those before its first label, which are in scope in every group)
      for (size_t i = mark; i < scratch.size(); ++i)
      {
        auto* s = static_cast<Stmt*>(scratch[i]);
        if (isKpp() && (s->kind == NodeKind::CaseStmt || s->kind == NodeKind::DefaultStmt))
        {
          head = std::min(head, declared.size());
          declared.resize(head); // each group is a scope of its own (design.md, No implicit fallthrough, rule 4)
        }
        if (s->kind == NodeKind::DeclStmt)
          for (Decl* d : static_cast<DeclStmt*>(s)->decls)
            if (auto* u = static_cast<UsingNameDecl*>(d); d->kind == NodeKind::UsingNameDecl && !u->isEnum && !u->name.empty() &&
                (u->name.last().symbol != UINT32_MAX || u->name.last().special == 2)) // (`using one::operator+;`)
            {
              auto same = std::find_if(declared.rbegin(), declared.rend(), [&](const UsingNameDecl* o) { return sameName(o->name.last(), u->name.last()); });
              if (same != declared.rend())
                u->besideInBlock = *same;
              declared.push_back(u);
            }
      }
    }

    Stmt* parseBlockAfter(BlockStmt* b)
    {
      if (!expect(P::LBrace, "expected '{'"))
        return b;
      size_t mark = scratch.size();
      const size_t usingsBefore = usingNames;
      LocalNamesMark blockNames(*this);
      while (!at(P::RBrace) && !at(TokenKind::End))
      {
        Stmt* s = parseStatement();
        if (s)
          scratch.push_back(s);
        if (s && isKpp() && (s->kind == NodeKind::CaseStmt || s->kind == NodeKind::DefaultStmt))
          blockNames.drop(); // each group is a scope of its own (design.md, No implicit fallthrough, rule 4)
      }
      if (usingNames > usingsBefore + 1)
        linkUsingDeclarations(mark);
      if (isKpp())
        implicitElses(mark, pos);
      b->stmts = makeSpan<Stmt*>(mark);
      b->endToken = pos;
      expect(P::RBrace, "expected '}'");
      if (inRecovery)
        inRecovery = false; // The block end is a reliable recovery point.
      return b;
    }

    // An asm statement, at asm, __asm or __asm__ (AsmStmt). GCC's: its qualifiers (volatile, inline and goto, in GCC's
    // spellings too), then in parentheses its template, and after colons (`::` is two) its outputs, inputs, clobbers
    // and an asm goto's labels; an operand is `[name] "constraint" (expression)`. MSVC's `__asm { ... }` and `__asm mov
    // eax, 1` are skipped, as before 2026-12-01 every asm statement was (code generation refuses them).
    Stmt* parseAsmStatement(uint32_t start)
    {
      advance();
      AsmStmt* s = node<AsmStmt>(start);
      for (;; advance())
      {
        std::string_view word = at(TokenKind::Keyword) || atIdent() ? spelling() : std::string_view();
        if (word == "volatile" || word == "__volatile__" || word == "__volatile")
          s->isVolatile = true;
        else if (word == "goto")
          s->isGoto = true;
        else if (word != "inline" && word != "__inline__" && word != "__inline")
          break;
      }
      if (!at(P::LParen))
      {
        if (at(P::LBrace))
          skipBalanced();
        else
          while (!at(P::Semi) && !at(P::RBrace) && !at(TokenKind::End))
            advance();
        accept(P::Semi);
        return s;
      }
      uint32_t open = pos;
      advance();
      // (after an error: the parentheses skipped, the ';' left to parseStatement's recovery, which skips past the next one)
      auto failed = [&]
      {
        pos = open;
        skipBalanced();
        if (!inRecovery)
          accept(P::Semi);
        return s;
      };
      auto literal = [&](const char* what) -> LiteralExpr*
      {
        if (!at(TokenKind::String))
        {
          error(what);
          return nullptr;
        }
        uint32_t strings = 0;
        while (at(TokenKind::String, strings))
          ++strings;
        uint32_t first = pos;
        auto* l = static_cast<LiteralExpr*>(parsePrimary());
        if (pos == first + strings)
          return l;
        // (C's `"movl " REG ", %0"`, a macro the literal would lose: code generation reads its string tokens)
        error("an asm statement's string is string literals alone, no name between them");
        return nullptr;
      };
      if (!(s->templ = literal("an asm statement's template is a string literal: `asm volatile(\"pause\")`")))
        return failed();
      s->gnu = true;
      std::vector<AsmStmt::Operand> operands[2];
      std::vector<LiteralExpr*> clobbers;
      int colons = 0;
      bool ok = true;
      while (ok && !at(P::RParen) && !at(TokenKind::End))
      {
        if (at(P::Colon) || at(P::ColonColon))
        {
          colons += at(P::ColonColon) ? 2 : 1;
          if (colons > (s->isGoto ? 4 : 3))
          {
            error("an asm statement has its template, outputs, inputs, clobbers and an asm goto's labels, no more");
            ok = false;
            break;
          }
          advance();
          continue;
        }
        if (colons == 1 || colons == 2)
        {
          AsmStmt::Operand o;
          if (accept(P::LBracket))
          {
            if (atIdent())
            {
              o.name = tok().id;
              advance();
            }
            ok = expect(P::RBracket, "expected ']' after an asm operand's name");
          }
          ok = ok && (o.constraint = literal("an asm operand is `\"constraint\" (expression)`: `\"=r\" (result)`"));
          ok = ok && expect(P::LParen, "an asm operand is `\"constraint\" (expression)`: `\"=r\" (result)`");
          if (ok)
          {
            o.expr = parseExpression();
            ok = expect(P::RParen, "expected ')' after an asm operand's expression");
          }
          operands[colons - 1].push_back(o);
        }
        else if (colons == 3)
        {
          LiteralExpr* clobber = literal("an asm statement's clobbers are string literals: `\"memory\"`");
          ok = clobber != nullptr;
          clobbers.push_back(clobber);
        }
        else if (colons == 4 && atIdent())
          advance(); // (an asm goto's label: code generation refuses asm goto)
        else
        {
          error(colons == 0 ? "expected ':' or ')' after an asm statement's template"
                            : "an asm goto's labels are names: `asm goto(\"jmp %l0\" : : : : done)`");
          ok = false;
        }
        if (ok && !at(P::RParen) && !at(P::Colon) && !at(P::ColonColon))
          ok = expect(P::Comma, "expected ',' or ':' in an asm statement");
      }
      if (!ok)
        return failed();
      s->basic = colons == 0;
      s->outputs = makeSpanOf(operands[0]);
      s->inputs = makeSpanOf(operands[1]);
      s->clobbers = makeSpanOf(clobbers);
      expect(P::RParen, "expected ')' at the end of an asm statement");
      expect(P::Semi, "expected ';'");
      return s;
    }

    Stmt* parseStatement()
    {
      DepthGuard guard(*this);
      if (depth > 400)
      {
        error("nesting too deep");
        recover();
        return nullptr;
      }
      uint32_t start = pos;
      size_t mark = scratch.size();
      size_t everyMark = everyAlternative.size();
      size_t namesMark = localNames.size(), valuesMark = templateValueNames.size();
      Stmt* s = parseStatementInner();
      if (!s || s->kind != NodeKind::DeclStmt)
      {
        localNames.resize(namesMark); // an if's, a for's, a handler's names are its own
        templateValueNames.resize(valuesMark);
      }
      if (!inRecovery && s && everyAlternative.size() > everyMark && !roles) // (format mode reads the statement as written)
      {
        // `u[]` (design.md 8.5): the statement once per alternative of the typed union u, in a switch on its tag. Its
        // tokens are written as that switch and read again.
        if (writeEveryAlternative(s, start, everyMark))
        {
          everyAlternative.resize(everyMark);
          scratch.resize(mark);
          pos = start;
          return parseStatement();
        }
        everyAlternative.resize(everyMark);
      }
      if (inRecovery)
      {
        everyAlternative.resize(everyMark);
        scratch.resize(mark);
        if (pos == start)
          advance();
        recover();
        ErrorStmt* e = node<ErrorStmt>(start);
        e->endToken = pos;
        return e;
      }
      return s;
    }

    Stmt* parseStatementInner()
    {
      pendingAttributes = 0;
      pendingAlignment = nullptr;
      pendingGnuPacked = false;
      pendingGnuAlignment = nullptr;
      pendingGnuMode = false;
      pendingGnuTarget = UINT32_MAX;
      pendingGnuReturnsTwice = false;
      pendingGnuConstructor = false;
      pendingGnuWeak = false;
      // `[[fallthrough]];`: C++'s spelling of `fallthrough;`.
      if (at(P::LBracket) && at(P::LBracket, 1) && atIdent(kwFallthrough, 2) && at(P::RBracket, 3) && at(P::RBracket, 4) && at(P::Semi, 5))
      {
        uint32_t start = pos;
        for (int i = 0; i < 6; ++i)
          advance();
        return node<FallthroughStmt>(start);
      }
      skipAttributes();
      if (pendingAttributes & ATTR_NoUniqueAddress)
        error("[[no_unique_address]] is for a data member that is no bit field");
      uint32_t start = pos;
      if (at(TokenKind::End))
        return nullptr;
      if (at(P::LBrace))
        return parseBlock();
      if (accept(P::Semi))
        return node<EmptyStmt>(start);
      if (at(TokenKind::Keyword))
      {
        switch (Kw(tok().id))
        {
          case Kw::if_:
          {
            // An `else if` chain is parsed here, link by link, not by a statement's recursion per link: the
            // nesting limit is for what a program nests, and a chain of thousands of branches is no nesting
            // (until 2026-11-10 one of about 350 links was "nesting too deep", and each link's recovery after it
            // skipped on: D's note, scratch\templates\e2\ifs).
            advance();
            IfStmt* s = node<IfStmt>(start);
            for (IfStmt* link = s;;)
            {
              if (accept(Kw::constexpr_))
                link->isConstexpr = true;
              if (at(Kw::consteval_) || (at(P::Bang) && at(Kw::consteval_, 1)))
              {
                // `if consteval { ... } else { ... }`, `if !consteval { ... }` (C++23): no condition.
                bool negated = accept(P::Bang);
                advance();
                link->ifConsteval = negated ? 2 : 1;
                link->cond = nullptr;
                if (!at(P::LBrace))
                  error("expected '{' after if consteval");
              }
              else
              {
                if (!expect(P::LParen, "expected '(' after if"))
                  return s;
                parseCondition(link->init, link->cond);
                expect(P::RParen, "expected ')'");
              }
              link->then = parseStatement();
              if (!accept(Kw::else_))
                return s;
              if (!at(Kw::if_) || inRecovery)
              {
                link->else_ = parseStatement();
                return s;
              }
              IfStmt* next = node<IfStmt>(pos);
              advance();
              link->else_ = next;
              link = next;
            }
          }
          case Kw::while_:
          {
            advance();
            WhileStmt* s = node<WhileStmt>(start);
            expect(P::LParen, "expected '('");
            Stmt* dummy = nullptr;
            parseCondition(dummy, s->cond);
            expect(P::RParen, "expected ')'");
            s->body = parseStatement();
            return s;
          }
          case Kw::do_:
          {
            advance();
            DoStmt* s = node<DoStmt>(start);
            s->body = parseStatement();
            if (!accept(Kw::while_))
              error("expected 'while' after do body");
            expect(P::LParen, "expected '('");
            s->cond = parseExpression();
            expect(P::RParen, "expected ')'");
            expect(P::Semi, "expected ';'");
            return s;
          }
          case Kw::for_:
            return parseFor();
          case Kw::switch_:
          {
            advance();
            SwitchStmt* s = node<SwitchStmt>(start);
            s->cRules = !isKpp();
            expect(P::LParen, "expected '('");
            parseCondition(s->init, s->cond);
            expect(P::RParen, "expected ')'");
            s->body = parseStatement();
            return s;
          }
          case Kw::case_:
          {
            advance();
            CaseStmt* s = node<CaseStmt>(start);
            s->value = parseTernaryNoColon();
            if (accept(P::Ellipsis))
              s->rangeEnd = parseTernaryNoColon();
            else if (at(P::Comma))
            {
              // `case A, B, C:`: one label of several values, as Go's and C#'s (kovarex, 2026-11-08). C++'s case takes a
              // conditional-expression, so a comma there is no comma operator.
              std::vector<Expr*> more;
              while (accept(P::Comma))
                more.push_back(parseTernaryNoColon());
              s->moreValues = makeSpanOf(more);
            }
            expect(P::Colon, "expected ':' after case");
            return s;
          }
          case Kw::default_:
            advance();
            expect(P::Colon, "expected ':' after default");
            return node<DefaultStmt>(start);
          case Kw::return_:
          case Kw::co_return_:
          {
            refuseCoroutine();
            advance();
            ReturnStmt* s = node<ReturnStmt>(start);
            if (!at(P::Semi))
              s->value = at(P::LBrace) ? parseBraceInit() : parseExpression();
            expect(P::Semi, "expected ';' after return");
            return s;
          }
          case Kw::break_:
            advance();
            expect(P::Semi, "expected ';'");
            return node<BreakStmt>(start);
          case Kw::continue_:
            advance();
            expect(P::Semi, "expected ';'");
            return node<ContinueStmt>(start);
          case Kw::goto_:
          {
            advance();
            GotoStmt* s = node<GotoStmt>(start);
            s->label = atIdent() ? tok().id : UINT32_MAX;
            advance();
            expect(P::Semi, "expected ';'");
            return s;
          }
          case Kw::try_:
          {
            advance();
            TryStmt* s = node<TryStmt>(start);
            s->body = parseBlock();
            s->handlers = parseHandlers();
            return s;
          }
          case Kw::asm_:
            return parseAsmStatement(start);
          case Kw::namespace_:
          case Kw::using_:
          case Kw::static_assert_:
          case Kw::template_:
          case Kw::typedef_:
          case Kw::class_:
          case Kw::struct_:
          case Kw::union_:
          case Kw::enum_:
          case Kw::static_:
          case Kw::constexpr_:
          case Kw::const_:
          case Kw::volatile_:
          case Kw::extern_:
          case Kw::thread_local_:
          case Kw::register_:
          case Kw::auto_:
          case Kw::inline_:
          case Kw::constinit_:
          case Kw::consteval_:
          case Kw::when_:
            return parseDeclStmt();
          case Kw::typename_:
            if (!typenameCastAhead())
              return parseDeclStmt();
            break;
          default:
            if (isBuiltinTypeKeyword(Kw(tok().id)) && !at(P::LParen, 1) && !at(P::LBrace, 1) && !at(P::ColonColon, 1))
              return parseDeclStmt();
            break;
        }
      }
      if (atIdent() && (spelling() == "__asm" || spelling() == "__asm__"))
        return parseAsmStatement(start);
      if (atIdent(kwFallthrough) && at(P::Semi, 1))
      {
        noteWord(pos);
        advance();
        advance();
        return node<FallthroughStmt>(start);
      }
      if (inTest && !roles && (atIdent(kwRequireThrows) || atIdent(kwCheckThrows)) && at(P::Less, 1))
      {
        noteWord(pos);
        spliceThrows(); // then an expression statement, below
      }
      if (inTest && atIdent(kwFail) && at(P::LParen, 1))
      {
        // fail(arguments...); in a test (design.md 8.7): fails and ends it, the arguments its
        // message (the runner's __kppMessage, false); kpp_check_failed's kind 3.
        noteWord(pos);
        AssertStmt* s = node<AssertStmt>(start);
        s->testKind = 3;
        advance();
        advance();
        s->startToken = s->endToken = pos;
        s->cond = syntheticCall(start, "__kppMessage", parseTestArguments());
        expect(P::RParen, "expected ')' after fail's arguments");
        expect(P::Semi, "expected ';' after fail");
        return s;
      }
      if (inTest && (atIdent(kwCheck) || atIdent(kwRequire)) && at(P::LParen, 1))
      {
        // check(cond); and require(cond); in a test (design.md 8.6): a comparison is evaluated by
        // the runner's __kppEqual (NotEqual, Less...), which keeps the operands for the message.
        // `check(cond, arguments...)` (8.7): `cond || __kppMessage(arguments...)`, the message made
        // only when cond fails.
        noteWord(pos);
        AssertStmt* s = node<AssertStmt>(start);
        s->testKind = atIdent(kwCheck) ? 1 : 2;
        advance();
        advance();
        s->startToken = pos;
        s->cond = parseAssignment();
        s->endToken = pos;
        // (a call, or `!call`: a failure shows its arguments, Emitter::checkedCallOf)
        Expr* called = s->cond->kind == NodeKind::UnaryExpr && P(static_cast<UnaryExpr*>(s->cond)->op) == P::Bang ? static_cast<UnaryExpr*>(s->cond)->operand : s->cond;
        s->checksCall = called->kind == NodeKind::CallExpr;
        if (s->cond->kind == NodeKind::BinaryExpr && !static_cast<BinaryExpr*>(s->cond)->isKeyword)
        {
          auto* b = static_cast<BinaryExpr*>(s->cond);
          const char* compare = P(b->op) == P::EqEq ? "__kppEqual" : P(b->op) == P::NotEq ? "__kppNotEqual" : P(b->op) == P::Less ? "__kppLess"
                              : P(b->op) == P::LessEq ? "__kppLessEqual" : P(b->op) == P::Greater ? "__kppGreater"
                              : P(b->op) == P::GreaterEq ? "__kppGreaterEqual" : nullptr;
          if (compare)
          {
            s->cond = syntheticCall(b->token, compare, {b->lhs, b->rhs});
            s->compares = true; // (the checker checks the comparison here, at b's operator: Walker::checkTestComparison)
            s->compareOp = b->op;
          }
        }
        if (accept(P::Comma))
        {
          BinaryExpr* either = node<BinaryExpr>(s->cond->token);
          either->lhs = s->cond;
          either->rhs = syntheticCall(s->cond->token, "__kppMessage", parseTestArguments());
          either->op = uint32_t(P::OrOr);
          either->isKeyword = false;
          s->cond = either;
        }
        expect(P::RParen, "expected ')' after the checked expression");
        expect(P::Semi, "expected ';' after check or require");
        return s;
      }
      // (C's and C++'s `assert(n > 0), ++n;`, a macro's use that begins a comma expression, is one, where kpp's assert is a
      // statement: until 2026-12-24 a conversion's parse error, "expected ';' after assert")
      const bool assertInComma = !isKpp() && atIdent(kwAssert) && at(P::LParen, 1) && at(P::Comma, int(closingToken(pos + 1) + 1 - pos));
      if ((atIdent(kwAssert) || atIdent(kwReleaseAssert)) && at(P::LParen, 1) && !assertInComma)
      {
        noteWord(pos);
        AssertStmt* s = node<AssertStmt>(start);
        s->release = atIdent(kwReleaseAssert);
        advance();
        advance();
        s->startToken = pos;
        // `assert(cond, pieces...)`: the pieces are its message, made only when cond fails, as check's (design.md 7,
        // kovarex 2026-11-17). Until then the parentheses held one expression, so `assert(x, "text")` was C++'s comma
        // operator and asserted the text's pointer, never null: it passed whatever x was, silently.
        s->cond = parseAssignment();
        s->endToken = pos;
        if (accept(P::Comma))
        {
          CallExpr* message = syntheticCall(s->cond->token, "__kppAssertMessage", parseTestArguments());
          NamePart std;
          std.symbol = symbols.intern("std");
          NamePart name = static_cast<NameExpr*>(message->callee)->name.parts[0];
          static_cast<NameExpr*>(message->callee)->name.parts = makeSpanOf(std::vector<NamePart>{std, name});
          BinaryExpr* either = node<BinaryExpr>(s->cond->token);
          either->lhs = s->cond;
          either->rhs = message;
          either->op = uint32_t(P::OrOr);
          either->isKeyword = false;
          s->cond = either;
          s->hasMessage = true;
        }
        expect(P::RParen, "expected ')' after the asserted expression");
        expect(P::Semi, "expected ';' after assert");
        return s;
      }
      // Label.
      if (atIdent() && at(P::Colon, 1) && !at(P::ColonColon, 1))
      {
        LabelStmt* s = node<LabelStmt>(start);
        s->label = tok().id;
        advance();
        advance();
        return s;
      }
      // Statements an object-like macro writes, in C and C++: a name in capitals before a case's label or its block's end,
      // which no expression statement is (libpng's `PNG_KNOWN_CHUNKS` in a switch, whose X macro writes
      // `case png_IHDR: return PNG_INDEX_IHDR;` ...).
      if (!isKpp() && atMacroName() && (at(Kw::case_, 1) || at(Kw::default_, 1) || at(P::RBrace, 1)))
      {
        MacroStmt* m = node<MacroStmt>(start);
        m->name = tok().id;
        advance();
        return m;
      }
      // A macro statement, C and C++ only: kpp has no macros, a call in capitals is a call and ends with ';'. Not in the C
      // the converter reads where a parenthesized declarator and its parameters or bound follow, a local pointer to a
      // function whose type is in capitals (OpenSSL's `WORK_STATE (*post_work)(SSL_CONNECTION *s, WORK_STATE wst);`, which
      // was a call and then "expected ')' (at 'wst')", and `MSG_PROCESS_RETURN (*process_message)(SSL_CONNECTION *s, PACKET
      // *pkt);` a call of products), which looksLikeDeclaration reads.
      if (!isKpp() && atMacroName() && at(P::LParen, 1) && !(out.cSource && parenthesisedDeclaratorAhead(1, true)))
      {
        uint32_t save = pos;
        size_t mark = scratch.size();
        size_t savedDiagnostics = out.diagnostics.size();
        uint32_t nodes = out.nodeCount;
        ExprStmt* s = node<ExprStmt>(start);
        s->expr = parseExpression();
        if (!inRecovery && accept(P::Semi))
          return s;
        if (!inRecovery && at(Kw::else_))
          return macroElse(s, start);
        if (!inRecovery && (at(P::RBrace) || atIdent() || at(TokenKind::Keyword)))
          return s; // Macro statement without ';', e.g. `WHEN_X(...)` on its own line.
        // Arguments that are not expressions (statements, types...): swallow the macro.
        inRecovery = false;
        out.diagnostics.resize(savedDiagnostics);
        scratch.resize(mark);
        out.nodeCount = nodes;
        restore(save);
        MacroStmt* m = node<MacroStmt>(start);
        m->name = tok().id;
        advance();
        skipBalanced();
        accept(P::Semi);
        return m;
      }
      if (looksLikeDeclaration())
        return parseDeclStmt();
      ExprStmt* s = node<ExprStmt>(start);
      s->expr = parseExpression();
      if (!isKpp() && !at(P::Semi) && !inRecovery && s->expr->kind == NodeKind::CallExpr &&
          static_cast<CallExpr*>(s->expr)->callee->kind == NodeKind::NameExpr &&
          (at(P::LBrace) || at(P::RBrace) || atIdent() || at(TokenKind::Keyword)))
        return at(Kw::else_) ? macroElse(s, start) : s; // Function-like macro expanding to a statement, used without ';'.
      expect(P::Semi, "expected ';' after expression");
      return s;
    }

    // Syntactic guess whether a statement starting with a name is a declaration.
    // At `ahead` tokens on, a declarator in parentheses: `(*name)(` or `(&name)(` (a pointer or
    // reference to a function), `(*name[N])(` or `(*name[N])[` (an array of pointers to functions
    // or to arrays). A call's first argument can start the same way (`f(*p);`, `f(&x);`,
    // `memcpy(&image[i * 4], &color, 3);`, `exchange(*items[0], *items[1]);`); no array of
    // references exists, so `(&name[` is always one.
    // unambiguous: the type before is one no expression starts with (a keyword's, a qualified or
    // template name's), so that `(*name)[N]` and `(&name)[N]`, a pointer to or reference to an array,
    // declare (`int (*rowPtr)[3] = grid + 1;`); not after a plain name, which may be a function's:
    // `row(*p)[0] = v;` is a call (a parser without the names' kinds cannot tell `Cell (*p)[2]`).
    // A pointer's cv-qualifiers before the name are the declarator's too (`int (*const fixed)(int)`,
    // a const pointer to a function; an expression has no `* const`).
    // Several pointers (`(**name)(int)`, `(*&name)(int)`) and nested parentheses are declarators too,
    // the latter after an unambiguous type only (`row(*(p))(1);` is a call).
    bool parenthesisedDeclaratorAhead(int ahead, bool unambiguous = false) const
    {
      if (!at(P::LParen, ahead))
        return false;
      ParenthesizedDeclarator found;
      int end = scanParenthesizedDeclarator(ahead, found);
      if (!end || !found.pointer || !found.named || (found.nested && !unambiguous))
        return false;
      if (found.subscripted)
        return !found.reference && (at(P::LParen, end) || at(P::LBracket, end));
      return at(P::LParen, end) || ((unambiguous || found.qualified) && (at(P::LBracket, end) || at(P::Assign, end))); // (`int (*p) = &x;`)
    }

    // At `(`: `(*)`, `(&)`, `(**)`, `(*const)`, `(*[2])`, `(C::*)`, `(*(*)(int))`, a declarator with no
    // name, which no expression reads like.
    bool abstractDeclaratorAhead() const
    {
      ParenthesizedDeclarator found;
      return scanParenthesizedDeclarator(0, found) && found.pointer && !found.named;
    }

    struct ParenthesizedDeclarator
    {
      bool pointer = false;     // a `*`, `&`, `&&` or `C::*` inside
      bool reference = false;   // an `&` or `&&` inside
      bool qualified = false;   // `*const`
      bool named = false;
      bool subscripted = false; // `(*name[2])`
      bool nested = false;      // `(*(*name))`
    };

    // At the `(` of token `i`: the index after its `)`, if what it holds reads like a declarator, or 0.
    // Only a nested declarator takes a function's parameters inside the parentheses (`(*(*name)(int))`):
    // `(*name(int))` declares a function, which a body does not (design.md 22).
    int scanParenthesizedDeclarator(int i, ParenthesizedDeclarator& found) const
    {
      ++i;
      for (;;)
      {
        if (at(P::Star, i))
          found.pointer = true, ++i;
        else if (at(P::Amp, i) || at(P::AndAnd, i))
          found.pointer = found.reference = true, ++i;
        else if (found.pointer && (at(Kw::const_, i) || at(Kw::volatile_, i) || atRestrict(i)))
          found.qualified = true, ++i;
        else if (found.pointer && at(P::Ellipsis, i))
          ++i;
        else if (int after = memberPointerAhead(i))
          found.pointer = true, i = after;
        else
          break;
      }
      if (at(P::LParen, i))
      {
        i = scanParenthesizedDeclarator(i, found);
        if (!i)
          return 0;
        found.nested = true;
        while (at(P::LParen, i) || at(P::LBracket, i))
          if (!(i = afterBalanced(i)))
            return 0;
      }
      else
      {
        if (atIdent(i))
          found.named = true, ++i;
        while (at(P::LBracket, i))
        {
          found.subscripted = true;
          if (!(i = afterBalanced(i)))
            return 0;
        }
      }
      return at(P::RParen, i) ? i + 1 : 0;
    }

    // At the `(` of token `i`: the index after its `)` if it holds a name and its bounds, `(r_internal[3])`, which a
    // declarator's parentheses hold for nothing (`BoundVert *(r_internal[3])` is `BoundVert *r_internal[3]`), or 0.
    int parenthesizedNameWithBounds(int i) const
    {
      if (!at(P::LParen, i) || !atIdent(i + 1) || !at(P::LBracket, i + 2))
        return 0;
      int end = i + 2;
      while (end && at(P::LBracket, end))
        end = afterBalanced(end);
      return end && at(P::RParen, end) ? end + 1 : 0;
    }

    // At the `(` of token `i`: the index after the bounds if it holds a name alone and bounds follow it, `(Transform)[3]`,
    // which a declarator's parentheses hold for nothing (`FVector4f(Transform)[3]` is `FVector4f Transform[3]`), or 0.
    int parenthesizedNameThenBounds(int i) const
    {
      if (!at(P::LParen, i) || !atIdent(i + 1) || !at(P::RParen, i + 2) || !at(P::LBracket, i + 3) || at(P::LBracket, i + 4))
        return 0;
      int end = i + 3;
      while (end && at(P::LBracket, end))
        end = afterBalanced(end);
      return end;
    }

    // At the `(` of token `i`, after the first parameter's type: whether it holds a name alone and a function's parameters
    // follow it, `bool(check)(ImBuf* buffer, void* user)`, which `bool check(ImBuf* buffer, void* user)` is without the
    // parentheses. Arguments there, `ID(seed)(value)`, call what `ID(seed)` gives: parameters are told by one that starts
    // with a keyword's type or `const`, or has a named type and a name; and none at all are a function's ([dcl.ambig.res] 1).
    bool parenthesizedNameThenParameters(int i)
    {
      if (!at(P::LParen, i) || !atIdent(i + 1) || !at(P::RParen, i + 2) || !at(P::LParen, i + 3))
        return false;
      const int end = afterBalanced(i + 3);
      if (!end || end == i + 5)
        return end != 0;
      for (int k = i + 4; k && k < end - 1; ++k)
      {
        const Token& t = tok(k);
        if ((t.getKind() == TokenKind::Keyword && (isBuiltinTypeKeyword(Kw(t.id)) || t.is(Kw::const_)) && !at(P::LParen, k + 1) &&
             !at(P::LBrace, k + 1) && !at(P::ColonColon, k + 1) && !at(P::Dot, k + 1)) || namedTypeAndNameAhead(k))
          return true;
        while (k && k < end - 1 && !at(P::Comma, k))
          k = at(P::LParen, k) || at(P::LBracket, k) ? afterBalanced(k) : k + 1;
        if (!k)
          return false;
      }
      return false;
    }

    // Whether token `i` is a pointer's `__restrict`, which kpp reads and leaves out.
    bool atRestrict(int i) const { return atIdent(i) && spelling(tok(i)) == "__restrict"; }

    // At the `(` or `[` of token `i`: the index after the one that closes it, or 0 at the file's end.
    int afterBalanced(int i) const
    {
      for (int depth = 0;; ++i)
      {
        if (at(TokenKind::End, i))
          return 0;
        if (at(P::LParen, i) || at(P::LBracket, i))
          ++depth;
        else if ((at(P::RParen, i) || at(P::RBracket, i)) && --depth == 0)
          return i + 1;
      }
    }

    // At the `(` of token `i`, after a type: whether what it holds can be a declarator, `(name)`, `(*name)`, `(name[3])`,
    // `(C::*name)`.
    bool declaratorInParentheses(int i) const
    {
      ++i;
      while (at(P::Star, i) || at(P::Amp, i) || at(P::AndAnd, i) || at(Kw::const_, i) || at(Kw::volatile_, i) || atRestrict(i))
        ++i;
      if (at(P::LParen, i))
        return declaratorInParentheses(i);
      while (atIdent(i) && at(P::ColonColon, i + 1))
        i += at(P::Star, i + 2) ? 3 : 2;
      return atIdent(i) && (at(P::RParen, i + 1) || at(P::LBracket, i + 1));
    }

    // At `typename`: whether the statement is an expression that begins with a functional cast to a dependent type, which
    // no declaration is ([stmt.ambig] 1): `typename T::Domain(id).fill(out);` (Unreal's Shader.h, every shader with
    // permutations), whose parentheses or braces are followed by a member's access, `typename T::Ref(to.data(), n) = from;`
    // (ceres's Eigen maps), whose parentheses hold no declarator, `typename T::Domain{id};`. `typename T::Domain(id);`
    // declares id in C++; in kpp it is an expression, as `T(x);` is (design.md 22).
    bool typenameCastAhead()
    {
      uint32_t save = pos;
      size_t mark = scratch.size();
      bool savedRecovery = inRecovery;
      size_t savedDiagnostics = out.diagnostics.size();
      uint32_t nodes = out.nodeCount;
      bool result = false;
      if (parseType() && (at(P::LParen) || at(P::LBrace)))
      {
        result = at(P::LBrace) || !(isKpp() ? parenthesisedDeclaratorAhead(0, true) || memberPointerAhead(1) > 0 : declaratorInParentheses(0));
        int level = 0;
        int ahead = 0;
        for (;; ++ahead)
        {
          if (at(TokenKind::End, ahead))
            break;
          if (at(P::LParen, ahead) || at(P::LBrace, ahead) || at(P::LBracket, ahead))
            ++level;
          else if ((at(P::RParen, ahead) || at(P::RBrace, ahead) || at(P::RBracket, ahead)) && --level == 0)
          {
            result = result || at(P::Dot, ahead + 1) || at(P::Arrow, ahead + 1);
            break;
          }
        }
      }
      restore(save);
      scratch.resize(mark);
      inRecovery = savedRecovery;
      out.diagnostics.resize(savedDiagnostics);
      out.nodeCount = nodes;
      return result;
    }

    bool looksLikeDeclaration()
    {
      if (at(P::LBracket) && at(P::LBracket, 1))
      {
        // `for ([[maybe_unused]] int i = 0, unused = 0; ...)`, `if ([[maybe_unused]] auto x = f(); ...)`: an attribute
        // before a for's init-statement or a condition is its declaration's ([stmt.pre]; `[[` opens nothing else,
        // [dcl.attr.grammar] 7), which parseDeclarationInner reads: what follows it decides (until 2026-12-02 the
        // attribute was read as a lambda, "expected a capture", spec language/attribute_before_a_for_or_condition_declaration)
        uint32_t save = pos;
        while (at(P::LBracket) && at(P::LBracket, 1))
        {
          int level = 0;
          do
          {
            if (at(P::LBracket))
              ++level;
            else if (at(P::RBracket))
              --level;
            advance();
          } while (level > 0 && !at(TokenKind::End));
        }
        bool result = looksLikeDeclaration();
        restore(save);
        return result;
      }
      if (at(TokenKind::Keyword))
      {
        switch (Kw(tok().id))
        {
          case Kw::const_: case Kw::volatile_: case Kw::static_: case Kw::constexpr_: case Kw::auto_:
          case Kw::struct_: case Kw::class_: case Kw::union_: case Kw::enum_:
          case Kw::extern_: case Kw::thread_local_: case Kw::register_: case Kw::typedef_: case Kw::using_:
          case Kw::inline_: case Kw::constinit_: case Kw::consteval_: case Kw::static_assert_:
            return true;
          case Kw::typename_:
            return !typenameCastAhead();
          case Kw::decltype_:
            break; // speculative path below
          case Kw::private_:
            // (`private i32 count = 0;`, `private(file) i32 count`: a local said to be no file's, its declaration read)
            if (isKpp() && !at(P::Colon, 1))
              return true;
            break;
          default:
            if (isBuiltinTypeKeyword(Kw(tok().id)) && at(P::LParen, 1) && memberPointerAhead(2))
              return true; // `int (Calc::*op)(int)`, `int (game::Calc::*op)(int)`: a pointer to a member
            if (isBuiltinTypeKeyword(Kw(tok().id)) && parenthesisedDeclaratorAhead(1, true))
              return true; // `void (*callback)();`, `int (*op)(int) = twice;`: a function pointer declarator
            if (isBuiltinTypeKeyword(Kw(tok().id)) && at(P::LParen, 1) && atIdent(2) && at(P::RParen, 3) && at(P::Assign, 4))
              return true; // `int (x) = 3;`: a cast's result is assigned to by no one
            return isBuiltinTypeKeyword(Kw(tok().id)) && !at(P::LParen, 1) && !at(P::LBrace, 1) && !at(P::ColonColon, 1);
        }
      }
      if (!atIdent() && !at(P::ColonColon) && !at(Kw::decltype_))
        return false;
      uint32_t save = pos;
      size_t mark = scratch.size();
      bool savedRecovery = inRecovery;
      size_t savedDiagnostics = out.diagnostics.size();
      uint32_t nodes = out.nodeCount;
      bool result = false;
      // Macro statement `MACRO(...);` is an expression (a call) unless followed by a declaration.
      if (skipMacroSpecifier())
        result = atIdent() || at(TokenKind::Keyword);
      if (!result)
      {
        Type* t = parseType();
        if (t)
        {
          if (atIdent())
            result = at(P::Semi, 1) || at(P::Assign, 1) || at(P::LParen, 1) || at(P::LBrace, 1) || at(P::Comma, 1) ||
                     at(P::LBracket, 1);
          if (atIdent() && !result)
          {
            // `T x` followed by anything else (e.g. a macro suffix) is still most likely a declaration;
            // not after an owner's `^` (`mask ^ out << flags;` is exclusive or: design.md 20).
            result = !toks[pos - 1].is(P::Caret) && !at(P::ColonColon, 1) && !at(P::Less, 1) && !at(P::Dot, 1) && !at(P::Arrow, 1) &&
                     !at(P::LParen, 1);
            if (at(P::LParen, 1))
              result = true;
          }
          else if (at(P::Star) || at(P::Amp) || at(P::AndAnd))
          {
            // `T* x` / `T& x`: after the suffixes an identifier must follow.
            while (at(P::Star) || at(P::Amp) || at(P::AndAnd) || at(Kw::const_))
              advance();
            result = atIdent() && (at(P::Semi, 1) || at(P::Assign, 1) || at(P::LParen, 1) || at(P::LBrace, 1) ||
                                   at(P::Comma, 1) || at(P::LBracket, 1) || at(P::RParen, 1));
          }
          else if (parenthesisedDeclaratorAhead(0, !(t->kind == NodeKind::NamedType && static_cast<NamedType*>(t)->name.parts.size() == 1 &&
                                                     !static_cast<NamedType*>(t)->name.parts[0].hasTemplateArgs && !static_cast<NamedType*>(t)->name.global) ||
                                                   isNumberTypeNamed(t) || isLocalTypeName(t)))
          {
            // A function pointer declarator `R (*f)(...)`, a pointer to an array `R (*p)[N]`; `f(*p);` and `f(&x);` are calls.
            // A number type's name and a local type's are no function's, so after them `(*p)[N]` declares as after a
            // keyword's type: `f32 (*rows)[4] = grid;` (Blender's `float (*diff_points)[2], (*fp)[2];`, converted with f32 for
            // float, read as a call of f32 indexed until 2026-12-13, its names not declared).
            result = true;
          }
          else if (at(P::LParen) && memberPointerAhead(1))
            result = true; // pointer to member declarator `R (C::*name)(...)`
          else if (int after = parenthesizedNameWithBounds(0); after && t->kind == NodeKind::PointerType &&
                   (at(P::Semi, after) || at(P::Assign, after) || at(P::Comma, after)))
            result = true; // `BoundVert *(found[3]) = {...};`: the type took the `*`, the name and its bounds follow in parentheses
          else if (at(P::LBracket) && autoUnderRefs(t))
            result = true;
          else if (at(Kw::static_) || at(Kw::thread_local_) || at(Kw::constexpr_) || at(Kw::inline_))
            result = true; // `TDesc<N, T...> static const Desc(...)`: the specifiers after the type (Unreal's RHIBreadcrumbs.h)
        }
      }
      restore(save);
      scratch.resize(mark);
      inRecovery = savedRecovery;
      out.diagnostics.resize(savedDiagnostics);
      out.nodeCount = nodes;
      return result;
    }

    Stmt* parseDeclStmt()
    {
      uint32_t start = pos;
      DeclStmt* s = node<DeclStmt>(start);
      size_t mark = scratch.size();
      carriedAttributes = pendingAttributes & (ATTR_MaybeUnused | ATTR_C); // (the statement read `[[maybe_unused]] int x;`'s attribute, `[[c]] enum E {...};`'s)
      skipMisplacedPrivate(Scope::Local);
      parseDeclarationInner(Scope::Local, {});
      s->decls = makeSpan<Decl*>(mark);
      declareLocals(s->decls);
      return s;
    }

    // Condition of if/while/switch: either an expression or a declaration `T x = e`, optionally
    // preceded by an init-statement `stmt;`.
    void parseCondition(Stmt*& init, Node*& cond, bool allowInit = true)
    {
      uint32_t save = pos;
      if (looksLikeDeclaration())
      {
        uint32_t start = pos;
        size_t mark = scratch.size();
        bool savedMode = conditionMode;
        conditionMode = true;
        parseDeclarationInner(Scope::Local, {});
        conditionMode = savedMode;
        bool declared = !inRecovery;
        if (inRecovery)
        {
          inRecovery = false;
          out.diagnostics.pop_back();
        }
        if (declared)
        {
          DeclStmt* d = node<DeclStmt>(start);
          d->decls = makeSpan<Decl*>(mark);
          // parseDeclarationInner consumed a ';' only if it was an init-statement.
          bool initStatement = toks[pos - 1].is(P::Semi) && allowInit;
          // A declaration in a condition is a variable with `= e` or `{e}`: `flags & MASK` and
          // `a && b` with variables on both sides are expressions that read like reference
          // declarations, and so are `p && f(p)` and `a & mask(a)` (a function declarator or a
          // parenthesized initializer, which a condition cannot have).
          bool uninitialised = false;
          if (!initStatement)
            for (Decl* x : d->decls)
            {
              if (x->kind == NodeKind::FunctionDecl)
                uninitialised = true;
              if (x->kind != NodeKind::VariableDecl || (x->flags & DF_Typedef))
                continue;
              auto* v = static_cast<VariableDecl*>(x);
              if (!v->init)
                uninitialised = true;
              else if (v->init->kind == NodeKind::FunctionalCastExpr && !static_cast<FunctionalCastExpr*>(v->init)->braced &&
                       static_cast<FunctionalCastExpr*>(v->init)->type == v->type)
                uninitialised = true; // `T x(args)`: direct initialization
            }
          if (!uninitialised)
          {
            declareLocals(d->decls);
            if (initStatement)
            {
              init = d;
              parseCondition(init, cond, false);
              if (!cond)
                cond = d;
              return;
            }
            cond = d;
            return;
          }
        }
        // Not actually a declaration: fall back to an expression.
        scratch.resize(mark);
        restore(save);
      }
      Expr* e = parseExpression();
      if (allowInit && accept(P::Semi))
      {
        ExprStmt* s = node<ExprStmt>(e ? e->token : pos);
        s->expr = e;
        init = s;
        Stmt* dummy = nullptr;
        parseCondition(dummy, cond, false);
        return;
      }
      cond = e;
    }

    // `for constexpr (typename T : types<A, B>) body` / `for constexpr (int i : {1, 2, 4}) body`
    // (design.md 8.2): the loop variable is a template parameter of the body, which is instantiated
    // once per element of the list.
    Stmt* parseForConstexpr(uint32_t start)
    {
      ForConstexprStmt* s = node<ForConstexprStmt>(start);
      ++forConstexprs;
      if (!expect(P::LParen, "expected '(' after for constexpr"))
        return s;
      TemplateParamDecl* v = decl<TemplateParamDecl>(pos);
      if (accept(Kw::typename_) || accept(Kw::class_))
        v->isType = true;
      else
      {
        v->isType = false;
        v->valueType = parseType();
        if (!v->valueType)
          error("expected the type of the for constexpr variable");
      }
      if (atIdent())
      {
        v->name = tok().id;
        advance();
      }
      else
        error("expected the name of the for constexpr variable");
      s->var = v;
      expect(P::Colon, "expected ':' in for constexpr");
      if (at(P::LBrace))
        s->list = parseBraceInit();
      else if (atIdent(kwTypes) && at(P::Less, 1))
        s->list = parseType(); // types<A, B, C>
      else
        s->list = parseExpression();
      expect(P::RParen, "expected ')' after for constexpr");
      if (!v->isType && v->name != UINT32_MAX)
        descriptorNames.push_back(v->name);
      declareLocal(v);
      const uint32_t typesBefore = typesMade;
      s->body = parseStatement();
      if (s->body && (s->body->kind == NodeKind::CaseStmt || s->body->kind == NodeKind::DefaultStmt))
      {
        // `for constexpr (typename T : kinds) case T::kind: return parse<T>();` inside a switch: the
        // label and the statement it labels are the body (the parser keeps labels as statements of
        // their own).
        std::vector<Stmt*> stmts{s->body};
        if (Stmt* labelled = parseStatement())
          stmts.push_back(labelled);
        BlockStmt* block = node<BlockStmt>(s->body->token);
        block->stmts = makeSpanOf(stmts);
        s->body = block;
      }
      if (typesMade != typesBefore)
        notePattern(s->body);
      if (!v->isType && v->name != UINT32_MAX)
        descriptorNames.pop_back();
      return s;
    }

    Stmt* parseFor()
    {
      uint32_t start = pos;
      advance();
      if (accept(Kw::constexpr_))
        return parseForConstexpr(start);
      if (!expect(P::LParen, "expected '(' after for"))
        return nullptr;
      // Range-for: `for (decl : range)`, or with an init-statement (C++20) `for (init; decl : range)`.
      // Detect by scanning for ':' at depth 0 before a second ';'.
      {
        int level = 0;
        int ternary = 0;
        bool isRange = false;
        int semis = 0;
        for (uint32_t i = pos; i < toks.size(); ++i)
        {
          const Token& t = toks[i];
          if (t.is(P::LParen) || t.is(P::LBracket) || t.is(P::LBrace)) ++level;
          else if (t.is(P::RParen) || t.is(P::RBracket) || t.is(P::RBrace))
          {
            if (level == 0) break;
            --level;
          }
          else if (level == 0 && t.is(P::Semi))
          {
            if (++semis == 2)
              break;
            ternary = 0;
          }
          else if (level == 0 && t.is(P::Question)) ++ternary;
          else if (level == 0 && t.is(P::Colon))
          {
            if (ternary > 0) --ternary;
            else { isRange = true; break; }
          }
          else if (t.getKind() == TokenKind::End) break;
        }
        // `for (init; decl : range)`: the init-statement and the loop in a block of their own, the
        // init's names scoped to the loop as C++ has them.
        BlockStmt* withInit = nullptr;
        Stmt* initStmt = nullptr;
        if (isRange && semis == 1)
        {
          withInit = node<BlockStmt>(start);
          if (looksLikeDeclaration())
            initStmt = parseDeclStmt();
          else
          {
            ExprStmt* e = node<ExprStmt>(pos);
            e->expr = parseExpression();
            expect(P::Semi, "expected ';' in for");
            initStmt = e;
          }
        }
        if (isRange)
        {
          RangeForStmt* s = node<RangeForStmt>(start);
          uint32_t declStart = pos;
          uint32_t flags = 0;
          parseDeclSpecifiers(flags);
          VariableDecl* v = decl<VariableDecl>(declStart);
          v->type = parseType();
          if (!v->type)
          {
            error("expected range variable type");
            return s;
          }
          Declarator d;
          d.type = v->type;
          parseDeclarator(d, Scope::Local);
          v->type = d.type;
          v->name = d.name;
          v->structuredBindings = d.structuredBindings;
          v->flags |= flags;
          s->var = v;
          expect(P::Colon, "expected ':' in range for");
          s->range = at(P::LBrace) ? parseBraceInit() : parseExpression();
          expect(P::RParen, "expected ')'");
          declareLocal(v);
          s->body = parseStatement();
          if (withInit)
          {
            withInit->stmts = makeSpanOf(std::vector<Stmt*>{initStmt, s});
            return withInit;
          }
          return s;
        }
      }
      ForStmt* s = node<ForStmt>(start);
      if (accept(P::Semi))
        s->init = nullptr;
      else if (looksLikeDeclaration())
        s->init = parseDeclStmt();
      else
      {
        ExprStmt* e = node<ExprStmt>(pos);
        e->expr = parseExpression();
        expect(P::Semi, "expected ';' in for");
        s->init = e;
      }
      if (!at(P::Semi))
      {
        Stmt* dummy = nullptr;
        parseCondition(dummy, s->cond, false);
      }
      // (a declaration in the condition, `for (; T x = next(); )`, took its ';' with it)
      if (!(s->cond && s->cond->kind == NodeKind::DeclStmt && toks[pos - 1].is(P::Semi)))
        expect(P::Semi, "expected ';' in for");
      if (!at(P::RParen))
        s->step = parseExpression();
      expect(P::RParen, "expected ')' after for");
      s->body = parseStatement();
      return s;
    }

    // --- expressions ---

    // Precedence climbing. Levels (low to high):
    // comma < assignment/ternary < || < && < | < ^ < & < ==,!= < <,>,<=,>= < <=> < <<,>> < +,- < *,/,% < .*,->* < unary < postfix
    Expr* parseExpression()
    {
      GreaterAllowed greater(noGreater); // (in brackets or a statement, never a template argument's own level)
      return parseCommaExpression();
    }
    // The same at the level it stands at: a conditional's middle operand, which has no brackets of its own, so in a template argument a
    // `>` in it ends the list, as in C++. `a < b ? a > 2 : b > (2)` is a comparison for that reason: read with the first `>` as an
    // operator, `b >` would end a list, `a<b ? a > 2 : b>(2)`, a call (spec language/greater_than_in_a_conditional_after_a_less_than).
    Expr* parseCommaExpression()
    {
      DepthGuard guard(*this);
      if (depth > 400)
      {
        error("nesting too deep");
        return node<ErrorExpr>(pos);
      }
      Expr* e = parseAssignment();
      while (at(P::Comma))
      {
        uint32_t opTok = pos;
        advance();
        if (at(P::Ellipsis))
        {
          advance();
          FoldExpr* f = node<FoldExpr>(opTok);
          f->lhs = e;
          f->rhs = nullptr;
          f->op = uint32_t(P::Comma);
          parseFoldEnd(f, 1); // `(pack , ... , init)`, `(init , ... , pack)`
          e = f;
          continue;
        }
        BinaryExpr* b = node<BinaryExpr>(opTok);
        b->lhs = e;
        b->op = uint32_t(P::Comma);
        b->isKeyword = false;
        b->rhs = parseAssignment();
        e = b;
      }
      return e;
    }

    // Pushes comma-separated assignment expressions (or brace-inits) onto scratch until `close`.
    void parseExpressionList(P close)
    {
      GreaterAllowed greater(noGreater);
      if (at(close))
        return;
      for (;;)
      {
        Expr* e = at(P::LBrace) ? parseBraceInit() : pointerTypeArgument(close) ? parseTypeAsExpr(pos) : parseAssignment();
        if (accept(P::Ellipsis))
        {
          UnaryExpr* u = node<UnaryExpr>(pos - 1);
          u->operand = e;
          u->op = uint32_t(P::Ellipsis);
          u->isKeyword = false;
          u->postfix = true;
          e = u;
        }
        scratch.push_back(e);
        if (!accept(P::Comma))
          break;
        if (at(close))
          break;
      }
    }

    // In the C or C++ the converter reads, a name and `*`s that end an argument are a pointer type, a macro's type argument
    // (SDL's `SDL_static_cast(Uint32 *, dst)`): no expression ends in `*`.
    bool pointerTypeArgument(P close) const
    {
      if (isKpp() || !atIdent() || !at(P::Star, 1))
        return false;
      int ahead = 1;
      while (at(P::Star, ahead))
        ++ahead;
      return at(P::Comma, ahead) || at(close, ahead);
    }

    // At `[` after `(T`: brackets, `)` and a brace, a compound literal of an array's type (`(int[]){1, 2}`).
    bool arrayCompoundLiteralAhead() const
    {
      int ahead = 0;
      while (at(P::LBracket, ahead))
        for (int depth = 0;; ++ahead)
        {
          if (at(TokenKind::End, ahead))
            return false;
          if (at(P::LBracket, ahead))
            ++depth;
          else if (at(P::RBracket, ahead) && --depth == 0)
          {
            ++ahead;
            break;
          }
        }
      return at(P::RParen, ahead) && at(P::LBrace, ahead + 1);
    }

    // A compound literal, or a member of one through `.` or `[]`: what `&` takes the address of.
    bool ofCompoundLiteral(Expr* e) const
    {
      for (;;)
        if (e->kind == NodeKind::ParenExpr)
          e = static_cast<ParenExpr*>(e)->inner;
        else if (e->kind == NodeKind::MemberExpr && static_cast<MemberExpr*>(e)->op == P::Dot)
          e = static_cast<MemberExpr*>(e)->base;
        else if (e->kind == NodeKind::IndexExpr)
          e = static_cast<IndexExpr*>(e)->base;
        else
          return e->kind == NodeKind::FunctionalCastExpr && toks[e->token].is(P::LParen);
    }

    BraceInitExpr* parseBraceInit()
    {
      GreaterAllowed greater(noGreater);
      uint32_t start = pos;
      BraceInitExpr* b = node<BraceInitExpr>(start);
      expect(P::LBrace, "expected '{'");
      size_t mark = scratch.size();
      std::vector<uint32_t> designators;
      std::vector<Expr*> indexes;
      bool designated = false;
      bool indexed = false;
      while (!at(P::RBrace) && !at(TokenKind::End))
      {
        // C's array designator, `[N] = value`, in the C the converter reads (a lambda's `[` is followed by no `=` after
        // its `]`): N kept per argument, which the conversion drops where it is the element's place (cArrayDesignators).
        if (!isKpp())
        {
          indexes.push_back(nullptr);
          if (at(P::LBracket) && arrayDesignatorAhead())
          {
            advance();
            indexes.back() = parseAssignment();
            indexed = true;
            expect(P::RBracket, "expected ']' after an array designator");
            expect(P::Assign, "expected '=' after an array designator");
          }
        }
        // Designated initializer `.x = 1` (or `.x{...}`): the member's name is kept per argument.
        uint32_t designator = UINT32_MAX;
        if (at(P::Dot) && atIdent(1))
        {
          advance();
          designator = tok().id;
          designated = true;
          advance();
          if (!accept(P::Assign))
          {
            if (at(P::LBrace))
            {
              Expr* member = parseBraceInit();
              static_cast<BraceInitExpr*>(member)->direct = true;
              scratch.push_back(member);
              designators.push_back(designator);
              if (!accept(P::Comma))
                break;
              continue;
            }
          }
        }
        Expr* e = at(P::LBrace) ? parseBraceInit() : parseAssignment();
        if (accept(P::Ellipsis))
        {
          UnaryExpr* u = node<UnaryExpr>(pos - 1);
          u->operand = e;
          u->op = uint32_t(P::Ellipsis);
          u->isKeyword = false;
          u->postfix = true;
          e = u;
        }
        scratch.push_back(e);
        designators.push_back(designator);
        if (!accept(P::Comma))
          break;
        if (inRecovery)
          break;
      }
      b->args = makeSpan<Expr*>(mark);
      if (designated)
        b->designators = makeSpanOf(designators);
      if (indexed)
      {
        indexes.resize(b->args.size());
        b->indexes = makeSpanOf(indexes);
      }
      expect(P::RBrace, "expected '}' to close initializer");
      return b;
    }

    // The else after a macro's use without ';', in the C or C++ the converter reads: the else of the if statement that the
    // macro is, as C pastes it (SDL_gpu_vulkan.c's `#define CHECK(ext) if (SDL_strcmp(name, "VK_" #ext) == 0) { ... }` in
    // `CHECK(KHR_swapchain) else CHECK(KHR_maintenance1) else ...`). To the parse, an if whose condition is the use and
    // whose branch is empty; the conversion writes the macro out over the use.
    Stmt* macroElse(ExprStmt* use, uint32_t start)
    {
      IfStmt* i = node<IfStmt>(start);
      i->cond = use->expr;
      i->then = node<EmptyStmt>(pos);
      advance();
      i->else_ = parseStatement();
      return i;
    }

    // At `[` in braces: brackets and `=` after them, C's array designator (`[VERT_SHADER_LINEPOINT] = {...}`).
    bool arrayDesignatorAhead() const
    {
      int ahead = 0;
      for (int depth = 0;; ++ahead)
      {
        if (at(TokenKind::End, ahead))
          return false;
        if (at(P::LBracket, ahead))
          ++depth;
        else if (at(P::RBracket, ahead) && --depth == 0)
          return at(P::Assign, ahead + 1);
      }
    }

    // A fold's operator as FoldExpr keeps it: the punctuator of one spelled as a word (`(a and ...)` is `(a && ...)`).
    uint32_t foldOperator(const Token& t) const
    {
      if (t.getKind() == TokenKind::Keyword)
        switch (Kw(t.id))
        {
          case Kw::or_: return uint32_t(P::OrOr);
          case Kw::and_: return uint32_t(P::AndAnd);
          case Kw::bitor_: return uint32_t(P::Pipe);
          case Kw::xor_: return uint32_t(P::Caret);
          case Kw::bitand_: return uint32_t(P::Amp);
          case Kw::not_eq_: return uint32_t(P::NotEq);
          default: break;
        }
      return t.id;
    }

    // [expr.prim.fold]'s fold-operator: a binary operator, the comma or an assignment.
    bool atFoldOperator()
    {
      bool isKeyword;
      return binaryPrecedence(tok(), isKeyword) >= 0 || at(P::Comma) || (at(TokenKind::Punctuator) && isAssignmentOp(P(tok().id)));
    }

    // After a fold's `...`: the second operator, which is the first one again ([expr.prim.fold] 3), and its operand.
    void parseFoldEnd(FoldExpr* f, int minPrecedence)
    {
      if (!atFoldOperator())
        return;
      if (foldOperator(tok()) != f->op)
      {
        error("a fold expression's two operators must be the same ([expr.prim.fold] 3)");
        return;
      }
      advance();
      f->rhs = parseBinary(minPrecedence);
    }

    static bool isAssignmentOp(P p)
    {
      switch (p)
      {
        case P::Assign: case P::PlusAssign: case P::MinusAssign: case P::StarAssign: case P::SlashAssign:
        case P::PercentAssign: case P::AmpAssign: case P::PipeAssign: case P::CaretAssign: case P::ShlAssign:
        case P::ShrAssign:
          return true;
        default:
          return false;
      }
    }

    Expr* parseAssignment() { return parseAssignmentImpl(true, true); }
    Expr* parseAssignmentNoBrace() { return parseAssignmentImpl(true, false); }
    // A conditional-expression, what a bit field's width is: `bool flag : 1 = false;` is a width
    // and a default member initializer, not an assignment.
    Expr* parseConditionalExpression()
    {
      Expr* lhs = parseLogicalOr();
      if (!at(P::Question))
        return lhs;
      uint32_t opTok = pos;
      advance();
      ConditionalExpr* c = node<ConditionalExpr>(opTok);
      c->cond = lhs;
      c->then = parseCommaExpression();
      expect(P::Colon, "expected ':' in conditional");
      c->else_ = parseConditionalExpression();
      return c;
    }
    Expr* parseTernaryNoColon() { return parseAssignmentImpl(false, true); }

    Expr* parseAssignmentImpl(bool allowTernary, bool allowBrace)
    {
      uint32_t start = pos;
      if (at(Kw::throw_))
      {
        advance();
        ThrowExpr* t = node<ThrowExpr>(start);
        t->operand = at(P::Semi) || at(P::RParen) || at(P::Comma) || at(P::Colon) ? nullptr : parseAssignment();
        return t;
      }
      if (at(Kw::co_yield_))
      {
        refuseCoroutine();
        advance();
      }
      Expr* lhs = parseLogicalOr();
      if (at(TokenKind::Punctuator) || at(Kw::and_eq_) || at(Kw::or_eq_) || at(Kw::xor_eq_))
      {
        // (`a and_eq b` is `a &= b`)
        P p = at(Kw::and_eq_) ? P::AmpAssign : at(Kw::or_eq_) ? P::PipeAssign : at(Kw::xor_eq_) ? P::CaretAssign : P(tok().id);
        if (isAssignmentOp(p))
        {
          uint32_t opTok = pos;
          advance();
          if (at(P::Ellipsis)) // `(a *= ...)`, `(r += ... += a)`
          {
            advance();
            FoldExpr* f = node<FoldExpr>(opTok);
            f->lhs = lhs;
            f->rhs = nullptr;
            f->op = uint32_t(p);
            parseFoldEnd(f, 1);
            return f;
          }
          BinaryExpr* b = node<BinaryExpr>(opTok);
          b->lhs = lhs;
          b->op = uint32_t(p);
          b->isKeyword = false;
          b->rhs = (at(P::LBrace) && allowBrace) ? parseBraceInit() : parseAssignmentImpl(true, allowBrace);
          return b;
        }
        if (p == P::Question && allowTernary)
        {
          uint32_t opTok = pos;
          advance();
          ConditionalExpr* c = node<ConditionalExpr>(opTok);
          c->cond = lhs;
          c->then = parseCommaExpression();
          expect(P::Colon, "expected ':' in conditional");
          c->else_ = parseAssignmentImpl(true, allowBrace);
          return c;
        }
        if (p == P::Elvis)
        {
          uint32_t opTok = pos;
          advance();
          ConditionalExpr* c = node<ConditionalExpr>(opTok);
          c->cond = lhs;
          c->then = nullptr;
          if (isKpp())
          {
            HeldExpr* held = holdOperand(lhs, opTok);
            c->cond = held->holder;
            c->then = held;
          }
          c->else_ = parseAssignmentImpl(true, allowBrace);
          return c;
        }
      }
      return lhs;
    }
    // Inside parentheses, brackets, braces or an argument list `>` and `>>` are operators again, whatever
    // encloses them: `b < ((i >> 8) & 3)` read as a trial template argument list. (Until 2026-12-23 not in the braces of a lambda, a
    // value or a requires-expression that is a template argument: `Pick<[] { return N > 3; }()>` was a parse error, and
    // `Pick<requires { requires N > 3; }>` was read as `requires N`, SILENT.)
    struct GreaterAllowed
    {
      explicit GreaterAllowed(bool& flag) : flag(flag), saved(flag) { flag = false; }
      ~GreaterAllowed() { flag = saved; }

      bool& flag;
      bool saved;
    };
    Expr* parseExpressionNoGreater(bool& sawLogical)
    {
      bool saved = noGreater;
      noGreater = true;
      uint32_t start = pos;
      Expr* e = parseAssignmentImpl(true, true);
      // Detect top-level && / || for the comparison heuristic: not one in parentheses or brackets
      // (`Expr<!(trivial<K> && trivial<V>)>()`, Unreal's UE_STATIC_DEPRECATE, is a template-id).
      int depth = 0;
      for (uint32_t i = start; i < pos; ++i)
        if (toks[i].is(P::LParen) || toks[i].is(P::LBracket) || toks[i].is(P::LBrace))
          ++depth;
        else if (toks[i].is(P::RParen) || toks[i].is(P::RBracket) || toks[i].is(P::RBrace))
          --depth;
        else if (depth == 0 && (toks[i].is(P::AndAnd) || toks[i].is(P::OrOr)))
          sawLogical = true;
      noGreater = saved;
      return e;
    }

    int binaryPrecedence(const Token& t, bool& isKeyword) const
    {
      isKeyword = false;
      if (t.getKind() == TokenKind::Keyword)
      {
        isKeyword = true;
        switch (Kw(t.id))
        {
          case Kw::or_: return 1;
          case Kw::and_: return 2;
          case Kw::bitor_: return 3;
          case Kw::xor_: return 4;
          case Kw::bitand_: return 5;
          case Kw::not_eq_: return 6;
          default: return -1;
        }
      }
      if (t.getKind() != TokenKind::Punctuator)
        return -1;
      switch (P(t.id))
      {
        case P::OrOr: return 1;
        case P::AndAnd: return 2;
        case P::Pipe: return 3;
        case P::Caret: return 4;
        case P::Amp: return 5;
        case P::EqEq: case P::NotEq: return 6;
        case P::Less: case P::LessEq: case P::GreaterEq: return 7;
        case P::Greater: return noGreater ? -1 : 7;
        case P::Spaceship: return 8;
        case P::Shl: return 9;
        case P::Shr: return noGreater ? -1 : 9;
        case P::Plus: case P::Minus: return 10;
        case P::Star: case P::Slash: case P::Percent: return 11;
        case P::DotStar: case P::ArrowStar: return 12;
        default: return -1;
      }
    }

    Expr* parseLogicalOr() { return parseBinary(1); }

    // beforeParameters: a lambda's parameter list follows the clause (requiresBeforeParameters).
    Expr* parseRequiresClause(bool beforeParameters = false)
    {
      Restore<bool> restoreRequires(inRequires, inRequires);
      Restore<bool> restoreBefore(requiresBeforeParameters);
      Restore<uint32_t> restoreStart(requiresStart, requiresStart);
      inRequires = true;
      requiresBeforeParameters = beforeParameters;
      requiresStart = pos;
      return parseLogicalOr();
    }

    // Whether a cast or a braced value may stand here: not at a requires clause's own level, whose `(isConvertible<U*, T*>)` may be
    // followed by the declaration's `implicit` or name, and `isSmall<T>` by the function's body, but in its parentheses and its
    // template arguments, as in any expression (`requires ((i32)sizeof(T) == 4)`). Until 2026-12-22 a parse error there.
    bool castsHere() const
    {
      if (!inRequires || noGreater)
        return true;
      int open = 0;
      for (uint32_t i = requiresStart; i < pos && i < toks.size(); ++i)
        if (toks[i].is(P::LParen) || toks[i].is(P::LBracket) || toks[i].is(P::LBrace))
          ++open;
        else if (toks[i].is(P::RParen) || toks[i].is(P::RBracket) || toks[i].is(P::RBrace))
          --open;
      return open > 0;
    }

    // The parameters of the requires-expressions in a requires clause (`requires requires (const
    // T& value) { value.save(); }`) belong to the declaration it constrains, which is parsed
    // after the clause: their types name its template parameters.
    static void adoptRequiresParams(Expr* e, Decl* owner, int depth = 0)
    {
      if (!e || depth > 32)
        return;
      switch (e->kind)
      {
        case NodeKind::ParenExpr: adoptRequiresParams(static_cast<ParenExpr*>(e)->inner, owner, depth + 1); break;
        case NodeKind::UnaryExpr: adoptRequiresParams(static_cast<UnaryExpr*>(e)->operand, owner, depth + 1); break;
        case NodeKind::BinaryExpr:
          adoptRequiresParams(static_cast<BinaryExpr*>(e)->lhs, owner, depth + 1);
          adoptRequiresParams(static_cast<BinaryExpr*>(e)->rhs, owner, depth + 1);
          break;
        case NodeKind::RequiresExpr:
          for (Decl* p : static_cast<RequiresExpr*>(e)->params)
            p->parent = owner;
          break;
        default: break;
      }
    }

    Expr* parseBinary(int minPrec)
    {
      Expr* lhs = parseUnary();
      for (;;)
      {
        bool isKeyword;
        int prec = binaryPrecedence(tok(), isKeyword);
        if (prec < minPrec)
          return lhs;
        // (In a template argument list `>=` is an operator, as in C++, where only `>` and `>>` end the list:
        // `Conditional<sizeof(From) >= sizeof(To), From, To>`, OpenTTD's math_func.hpp.)
        if (noGreater && at(P::ShrAssign))
          return lhs;
        uint32_t opTok = pos;
        // `a bitand b` is `a & b` ([lex.digraph] 2: an alternative token is its primary one in all but
        // spelling): its class's operator& too. Until 2026-11-10 one kept as a keyword was typed as an
        // arithmetic result and refused by codegen ("this keyword operator"), and `and`/`or` never
        // called a class's operator&&/||.
        uint32_t op = foldOperator(tok());
        advance();
        // Fold expression `pack op ...`
        if (at(P::Ellipsis))
        {
          advance();
          FoldExpr* f = node<FoldExpr>(opTok);
          f->lhs = lhs;
          f->op = foldOperator(toks[opTok]);
          f->rhs = nullptr;
          parseFoldEnd(f, prec + 1); // ( pack op ... op init )
          lhs = f;
          continue;
        }
        Expr* rhs = parseBinary(prec + 1);
        // No chained comparison without parentheses (design.md 22): `a < b > c` (which C++ reads as
        // `(a < b) > c`, a template-id to a reader), `a < b < c`, `a == b != c`. kpp's own sources
        // only: the converter's C++ input keeps C++'s reading.
        if (isKpp() && !isKeyword && lhs->kind == NodeKind::BinaryExpr && !static_cast<BinaryExpr*>(lhs)->isKeyword)
        {
          auto relational = [](uint32_t o) { return o == uint32_t(P::Less) || o == uint32_t(P::Greater) || o == uint32_t(P::LessEq) || o == uint32_t(P::GreaterEq); };
          auto equality = [](uint32_t o) { return o == uint32_t(P::EqEq) || o == uint32_t(P::NotEq); };
          uint32_t inner = static_cast<BinaryExpr*>(lhs)->op;
          if ((relational(op) && relational(inner)) || (equality(op) && equality(inner)))
            out.diagnostics.push_back({opTok, "a comparison of a comparison needs parentheses: `(a < b) > c`, or `a < b && b > c` (design.md 22)"});
        }
        BinaryExpr* b = node<BinaryExpr>(opTok);
        b->lhs = lhs;
        b->rhs = rhs;
        b->op = op;
        b->isKeyword = false;
        // `(HANDLE) -1`: a cast when HANDLE is a type, which only the resolver knows (ParsedFile::castCandidates).
        Expr* paren = lhs; // also under casts: `(long long)(HANDLE) -2`
        while (paren->kind == NodeKind::CastExpr && static_cast<CastExpr*>(paren)->operand)
          paren = static_cast<CastExpr*>(paren)->operand;
        // Not where the name is a local variable's (localNames): `(count) - 1` subtracts, whatever type of the program
        // is named count (a local type's name was read as a cast already, parseUnary). Also `(uint32)(uint8) *p`, read
        // as the call `(uint32)(uint8)` (Unreal's Utf8Iterator, two typedefs of the program): two casts if both are types.
        auto parenthesisedName = [](Expr* x) {
          return x && x->kind == NodeKind::ParenExpr && static_cast<ParenExpr*>(x)->inner &&
                 static_cast<ParenExpr*>(x)->inner->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(static_cast<ParenExpr*>(x)->inner) : nullptr;
        };
        NameExpr* castName = parenthesisedName(paren);
        bool notLocalValues = castName && !localValueName(castName->name);
        if (!castName && paren->kind == NodeKind::CallExpr && static_cast<CallExpr*>(paren)->args.size() == 1 &&
            static_cast<CallExpr*>(paren)->args[0]->kind == NodeKind::NameExpr && (castName = parenthesisedName(static_cast<CallExpr*>(paren)->callee)))
          notLocalValues = !localValueName(castName->name) && !localValueName(static_cast<NameExpr*>(static_cast<CallExpr*>(paren)->args[0])->name);
        if (!isKeyword && !isC() && notLocalValues &&
            (op == uint32_t(P::Minus) || op == uint32_t(P::Plus) || op == uint32_t(P::Star) || op == uint32_t(P::Amp)))
          out.castCandidates.push_back({b, currentParent});
        lhs = b;
      }
    }

    Expr* parseUnary()
    {
      DepthGuard guard(*this);
      if (depth > 400)
      {
        error("nesting too deep");
        return node<ErrorExpr>(pos);
      }
      uint32_t start = pos;
      if (at(TokenKind::Punctuator))
      {
        P p = P(tok().id);
        switch (p)
        {
          case P::PlusPlus: case P::MinusMinus: case P::Plus: case P::Minus: case P::Bang: case P::Tilde:
          case P::Star: case P::Amp: case P::AndAnd:
          {
            // `&&x` is no operation of kpp's: GNU C's address of a label, `&&label`, it does not have. Until 2026-12-14 it
            // was a unary operator that nothing evaluated, and a template's default `bool IsVector = && bool(...)` (Eigen's,
            // which a conversion had cut) passed with no error and picked the primary template, silently. (In C and C++,
            // the conversion's parse, it is read as before: what is written of it is an error in kpp.)
            if (p == P::AndAnd && isKpp())
              error("`&&` before an operand: kpp has no unary `&&` (the address of a label, GNU's `&&label`, is not supported)");
            // `~Foo()` could be a destructor name in `obj.~Foo()` but that goes through member parsing.
            advance();
            UnaryExpr* u = node<UnaryExpr>(start);
            u->op = uint32_t(p);
            u->isKeyword = false;
            u->postfix = false;
            u->operand = parseUnary();
            if (p == P::Amp && !isKpp() && ofCompoundLiteral(u->operand))
              errorAt(start, "the address of a compound literal, `&(T){...}`: C's lives to the end of its block, and "
                             "kpp's `T{...}`, which the conversion writes, to the end of its full expression");
            if (p == P::Amp && isObjectThis(u->operand))
            {
              // `&this`: the pointer itself, never a class's unary operator& (design.md 23d)
              ThisExpr* t = static_cast<ThisExpr*>(static_cast<UnaryExpr*>(u->operand)->operand);
              t->form = 2;
              t->token = start;
              return t;
            }
            return u;
          }
          case P::Ellipsis:
          {
            // Fold expression `( ... op pack )`.
            advance();
            if (atFoldOperator())
            {
              FoldExpr* f = node<FoldExpr>(start);
              f->op = foldOperator(tok());
              advance();
              f->lhs = nullptr;
              f->rhs = parseBinary(1);
              return f;
            }
            error("unexpected '...'");
            return node<ErrorExpr>(start);
          }
          case P::ColonColon:
            if (at(Kw::new_, 1) || at(Kw::delete_, 1))
            {
              advance();
              Expr* e = parseUnary();
              if (e->kind == NodeKind::NewExpr) static_cast<NewExpr*>(e)->global = true;
              else if (e->kind == NodeKind::DeleteExpr) static_cast<DeleteExpr*>(e)->global = true;
              return e;
            }
            break;
          default:
            break;
        }
      }
      if (at(TokenKind::Keyword))
      {
        switch (Kw(tok().id))
        {
          case Kw::not_: case Kw::compl_:
          {
            advance();
            UnaryExpr* u = node<UnaryExpr>(start);
            u->op = uint32_t(Kw(toks[start].id) == Kw::not_ ? P::Bang : P::Tilde); // (`not x` is `!x`, as for the binary ones)
            u->isKeyword = false;
            u->postfix = false;
            u->operand = parseUnary();
            return u;
          }
          case Kw::sizeof_: case Kw::alignof_:
          {
            SizeofExpr* s = node<SizeofExpr>(start);
            s->sizeofKind = Kw(tok().id);
            advance();
            if (accept(P::Ellipsis))
              s->isPack = true;
            if (at(P::LParen) && !atFunctionText(1)) // (`sizeof(__func__)`: an array, no type; until 2026-12-29 "not declared")
            {
              uint32_t save = pos;
              size_t mark = scratch.size();
              advance();
              Type* t = parseType();
              if (t && at(P::LBracket))
                t = parseArraySuffixes(t); // sizeof(int[4])
              if (t && at(P::RParen))
              {
                // (a name here, or under subscripts, `sizeof(nums[1])`, may be a variable's: NamedType::sizeofOperand)
                Type* named = t;
                bool sized = true;
                while (named->kind == NodeKind::ArrayType && static_cast<ArrayType*>(named)->element)
                {
                  sized = sized && static_cast<ArrayType*>(named)->size;
                  named = static_cast<ArrayType*>(named)->element;
                }
                if (named->kind == NodeKind::NamedType)
                  static_cast<NamedType*>(named)->sizeofOperand = true;
                // `sizeof(view[0])`: the subscripts read as an expression too (ArrayType::asIndex), which the walk takes
                // when the name is a variable whose element a class's operator[] gives.
                if (t->kind == NodeKind::ArrayType && sized && named->kind == NodeKind::NamedType && !roles && splitsFrom(save).empty())
                  static_cast<ArrayType*>(t)->asIndex = indexReading(save + 1, pos);
                advance();
                s->type = t;
                return s;
              }
              restore(save);
              scratch.resize(mark);
            }
            s->operand = parseUnary();
            return s;
          }
          case Kw::noexcept_:
            if (at(P::LParen, 1))
            {
              // The noexcept operator: whether its operand cannot throw, which the resolver decides
              // (GlobalScope::canThrow; it was `true` whatever the operand, a silent wrong answer).
              NoexceptExpr* n = node<NoexceptExpr>(start);
              advance();
              advance();
              n->operand = parseExpression();
              expect(P::RParen, "expected ')' after the noexcept operator's operand");
              return n;
            }
            break;
          case Kw::new_:
            return parseNew(start);
          case Kw::delete_:
          {
            advance();
            DeleteExpr* d = node<DeleteExpr>(start);
            d->global = false;
            d->isArray = false;
            if (at(P::LBracket) && at(P::RBracket, 1))
            {
              advance();
              advance();
              d->isArray = true;
            }
            d->operand = parseUnary();
            return d;
          }
          case Kw::co_await_:
            refuseCoroutine();
            advance();
            return parseUnary();
          case Kw::static_cast_: case Kw::dynamic_cast_: case Kw::reinterpret_cast_: case Kw::const_cast_:
          {
            NamedCastExpr* c = node<NamedCastExpr>(start);
            c->castKind = Kw(tok().id);
            advance();
            noteRole(pos, FormatTemplateOpen);
            expect(P::Less, "expected '<' after cast");
            c->type = parseType();
            if (!c->type)
              error("expected type in cast");
            noteRole(pos, FormatTemplateClose);
            if (!acceptTemplateClose())
              error("expected '>' after cast type");
            // (in the C++ that the converter reads, a name there is an object-like macro whose text brings the
            // parentheses, which the converter writes: Blender's bpy_app.cc `reinterpret_cast<void *>
            // G_FLAG_INTERNET_OVERRIDE_PREF_ANY`, until 2026-12-14 "expected '(' in cast", and the rest of the file
            // written as C++ wrote it)
            if (dialect == Dialect::Cpp && atIdent() && !at(P::LParen, 1) && !at(P::ColonColon, 1) && !at(P::Less, 1))
            {
              c->operand = parseNameExpr(pos);
              return parsePostfix(c);
            }
            expect(P::LParen, "expected '(' in cast");
            c->operand = parseExpression();
            expect(P::RParen, "expected ')' in cast");
            return parsePostfix(c);
          }
          case Kw::requires_:
          {
            // requires(params) { expr; typename T::x; { expr } -> Constraint; requires expr; }
            advance();
            RequiresExpr* r = node<RequiresExpr>(start);
            GreaterAllowed greater(noGreater);
            // Its parameters and requirements are ordinary declarations and expressions, also
            // inside a requires clause (`requires requires (T t) { (int)t; }`).
            bool savedRequires = inRequires;
            inRequires = false;
            Restore<bool> restoreRequires(inRequires, savedRequires);
            if (accept(P::LParen))
            {
              size_t mark = scratch.size();
              if (!at(P::RParen))
                for (;;)
                {
                  Decl* p = parseParameter();
                  if (!p)
                    break;
                  scratch.push_back(p);
                  if (!accept(P::Comma))
                    break;
                }
              r->params = makeSpan<Decl*>(mark);
              expect(P::RParen, "expected ')' after the requires parameters");
            }
            if (expect(P::LBrace, "expected '{' after requires"))
            {
              std::vector<Expr*> requirements;
              std::vector<Type*> typeRequirements;
              std::vector<Type*> resultConstraints; // (one per requirement)
              std::vector<uint8_t> noexceptRequired; // (one per requirement)
              std::vector<Expr*> nested;
              while (!at(P::RBrace) && !at(TokenKind::End))
              {
                if (accept(Kw::typename_))
                {
                  if (Type* t = parseType())
                    typeRequirements.push_back(t);
                }
                else if (accept(P::LBrace))
                {
                  Expr* e = parseExpression();
                  expect(P::RBrace, "expected '}' after the compound requirement");
                  // `{ t.size() } noexcept`: the expression must not be potentially-throwing (until
                  // 2026-11-10 skipped: never checked, so a concept asking for it held for a size() that may throw).
                  bool required = accept(Kw::noexcept_);
                  Type* constraint = nullptr;
                  if (at(P::Arrow))
                    noteRole(pos, FormatTrailingArrow);
                  if (accept(P::Arrow))
                  {
                    // `-> Integral`, `-> SameAs<int>`: the result's type-constraint, checked as
                    // Integral<decltype((e))> (until 2026-11-06 skipped: never checked).
                    constraint = parseType();
                    if (!constraint || constraint->kind != NodeKind::NamedType)
                      error("expected a type-constraint after '->' in a compound requirement");
                  }
                  if (e)
                  {
                    requirements.push_back(e);
                    resultConstraints.push_back(constraint);
                    noexceptRequired.push_back(required);
                  }
                }
                else if (accept(Kw::requires_))
                {
                  // A nested requirement: its expression must hold (until 2026-11-06 it was taken for a
                  // simple requirement, which holds when the expression is well-formed).
                  if (Expr* e = parseExpression())
                    nested.push_back(e);
                }
                else
                {
                  if (Expr* e = parseExpression())
                  {
                    requirements.push_back(e);
                    resultConstraints.push_back(nullptr);
                    noexceptRequired.push_back(0);
                  }
                }
                if (!accept(P::Semi))
                {
                  // (what follows a requirement that is none: until 2026-12-23 skipped without a word)
                  if (!at(P::RBrace))
                    error("expected ';' after a requirement");
                  while (!at(P::Semi) && !at(P::RBrace) && !at(TokenKind::End))
                    advance();
                  accept(P::Semi);
                }
              }
              expect(P::RBrace, "expected '}' after the requirements");
              r->requirements = makeSpanOf(requirements);
              r->typeRequirements = makeSpanOf(typeRequirements);
              r->resultConstraints = makeSpanOf(resultConstraints);
              r->noexceptRequired = makeSpanOf(noexceptRequired);
              r->nested = makeSpanOf(nested);
            }
            return r;
          }
          default:
            break;
        }
      }
      // C-style cast `(Type)expr`.
      if (at(P::LParen) && castsHere())
      {
        uint32_t save = pos;
        size_t mark = scratch.size();
        uint32_t nodes = out.nodeCount;
        advance();
        Type* t = parseType();
        if (t && !isKpp() && at(P::LBracket) && arrayCompoundLiteralAhead())
          errorAt(pos, "a compound literal of an array's type, `(T[]){...}`: kpp has no value of one, and C reads a "
                       "pointer to it for as long as its block runs");
        if (t && at(P::RParen))
        {
          advance();
          // C's compound literal `(T){...}`, in the C or C++ the converter reads: a value of T, which the conversion writes
          // `T{...}` (SDL's `return (VkComponentMapping){...};`, `X11_XSyncCreateCounter(display, (XSyncValue){0, 0})`);
          // `(T)` before a brace is no cast and no parenthesised expression.
          if (!isKpp() && at(P::LBrace))
          {
            if (t->kind != NodeKind::NamedType)
              errorAt(start, "a compound literal of a type that is no name (a pointer's, a const one's, a builtin one's): "
                             "kpp writes a value of a type by its name, `T{...}`");
            FunctionalCastExpr* literal = node<FunctionalCastExpr>(start);
            literal->type = t;
            literal->braced = true;
            size_t braces = scratch.size();
            scratch.push_back(parseBraceInit());
            literal->args = makeSpan<Expr*>(braces);
            return parsePostfix(literal);
          }
          if (looksLikeCastOperand(t) || parenthesisedTypeAhead())
          {
            CastExpr* c = node<CastExpr>(start);
            c->type = t;
            c->operand = parseUnary();
            return c;
          }
        }
        restore(save);
        scratch.resize(mark);
        out.nodeCount = nodes;
      }
      return parsePostfix(parsePrimary());
    }

    // At `(` after `(T)`: a parenthesised type that only a type can be (`(long long)`, `(char*)`,
    // `(const Item&)`), which no call's argument list is, so `(T)` casts what follows:
    // `(HANDLE)(long long)-1` is `(HANDLE)((long long)-1)`.
    bool parenthesisedTypeAhead()
    {
      if (!at(P::LParen))
        return false;
      uint32_t save = pos;
      size_t mark = scratch.size();
      uint32_t nodes = out.nodeCount;
      advance();
      Type* t = parseType();
      // (kpp's numbers too: OpenTTD's `(ScriptRoad::RoadType)(int)(::RoadVehicle::Get(vehicle_id))->roadtype`, converted
      // with i32 for int, is `(ScriptRoad::RoadType)((i32)((...)->roadtype))`, where until 2026-12-02 the parse read the
      // casts as calls, which the walk made casts of `(...)` alone: `(Box)(i32)(item).kind` took the member of a Box.)
      bool type = t && at(P::RParen) &&
                  (t->kind != NodeKind::NamedType || isTemplateTypeName(t) || isLocalTypeName(t) || isNumberTypeNamed(t));
      // Or a parenthesised name that a name, literal, `!`, `~` or `::` follows, which only a cast can be
      // followed by: `(uint32)(uint8)Pos[1]` (Unreal's Utf8Iterator.cpp) is `(uint32)((uint8)Pos[1])`, and OpenTTD's
      // `(ScriptRoad::RoadType)(uint)::RoadVehInfo(engine_id)->roadtype` casts `(uint)::RoadVehInfo(...)`.
      if (t && !type && at(P::RParen))
      {
        advance();
        type = atIdent() || at(TokenKind::Number) || at(TokenKind::String) || at(TokenKind::Char) || at(P::Bang) || at(P::Tilde) ||
               at(Kw::this_) || at(Kw::true_) || at(Kw::false_) || at(Kw::nullptr_) || at(P::ColonColon);
      }
      restore(save);
      scratch.resize(mark);
      out.nodeCount = nodes;
      return type;
    }

    bool looksLikeCastOperand(Type* t) const
    {
      // After `(T)`: a cast if T is obviously a type (builtin, pointer, const...) or the next
      // token cannot continue an expression that `(T)` started.
      bool obviousType = t->kind != NodeKind::NamedType || isTemplateTypeName(t) || isLocalTypeName(t);
      if (!obviousType && isC())
      {
        const QualifiedName& name = static_cast<NamedType*>(t)->name;
        obviousType = name.parts.size() == 1 && !name.parts[0].hasTemplateArgs && cTypedefNames.count(name.parts[0].symbol);
      }
      if (!obviousType)
        obviousType = isNumberTypeName(spelling(toks[t->token]));
      if (obviousType)
        return atIdent() || at(TokenKind::Number) || at(TokenKind::String) || at(TokenKind::Char) || at(P::LParen) ||
               at(P::Minus) || at(P::Plus) || at(P::Bang) || at(P::Tilde) || at(P::Star) || at(P::Amp) ||
               at(P::PlusPlus) || at(P::MinusMinus) || at(TokenKind::Keyword) || at(P::ColonColon) || at(P::LBracket);
      // (a type with template arguments that a lambda follows is cast too: `(TFunctionRef<R(R, R)>)[](R W, R H) -> R { ... }`,
      // Unreal's FitOrientedBox2.h; a name alone, which could be an array whose element is called, `(handlers)[i](x)`, where
      // nothing but a lambda is it, `(FContextAllocator)[](const FPCGInitializeElementParams&) { return new FPCGContext(); }`;
      // and a name before a `++` or `--` that a name follows, `(uint32)++NumAllocatedPages`)
      return atIdent() || at(TokenKind::Number) || at(TokenKind::String) || at(TokenKind::Char) || at(P::Bang) ||
             at(P::Tilde) || at(Kw::this_) || at(Kw::sizeof_) || at(Kw::new_) || at(Kw::true_) || at(Kw::false_) ||
             at(Kw::nullptr_) || at(P::ColonColon) || at(Kw::static_cast_) || at(Kw::reinterpret_cast_) ||
             at(Kw::const_cast_) || at(Kw::dynamic_cast_) || startsTypeOperand() || (hasTemplateArguments(t) ? lambdaAhead() : onlyLambdaAhead()) ||
             ((at(P::PlusPlus) || at(P::MinusMinus)) && (atIdent(1) || at(P::ColonColon, 1) || at(Kw::this_, 1)));
    }

    static bool hasTemplateArguments(const Type* t)
    {
      if (t->kind != NodeKind::NamedType)
        return false;
      const QualifiedName& name = static_cast<const NamedType*>(t)->name;
      for (size_t i = 0; i < name.parts.size(); ++i)
        if (name.parts[i].hasTemplateArgs)
          return true;
      return false;
    }

    // At `[`: a lambda's introducer, its `]` followed by the lambda's body, its template parameters, or its parameters and
    // then its body, `->`, `mutable`, `constexpr`, `consteval`, `noexcept`, `static`, `requires` or an attribute
    // (`[](i32 w, i32 h) -> i32 { ... }`, `[factor](i32 x) { ... }`, `[] { ... }`, `[]<typename T>(T x) { ... }`). Not a
    // subscript, called or compared: `[i](x);`, `[i] < limit`.
    bool lambdaAhead() const
    {
      if (!at(P::LBracket) || at(P::LBracket, 1))
        return false;
      int close = closingOf(0);
      if (close < 0 || !at(P::RBracket, close))
        return false;
      if (at(P::LBrace, close + 1))
        return true;
      if (at(P::Less, close + 1))
        return at(Kw::typename_, close + 2) || at(Kw::class_, close + 2) || at(Kw::auto_, close + 2);
      if (!at(P::LParen, close + 1))
        return false;
      int parameters = closingOf(close + 1);
      if (parameters < 0 || !at(P::RParen, parameters))
        return false;
      int next = parameters + 1;
      return at(P::LBrace, next) || at(P::Arrow, next) || at(Kw::mutable_, next) || at(Kw::constexpr_, next) ||
             at(Kw::consteval_, next) || at(Kw::noexcept_, next) || at(Kw::static_, next) || at(Kw::requires_, next) ||
             (at(P::LBracket, next) && at(P::LBracket, next + 1));
    }

    // Such an introducer that no subscript is, `[]`, `[=...]`, `[&]` or `[&, ...]`, or a lambda whose result is not what a `->`
    // after a call of the element could be, `(handlers)[i](x)->y`.
    bool onlyLambdaAhead() const
    {
      if (!lambdaAhead())
        return false;
      if (at(P::RBracket, 1) || at(P::Assign, 1) || (at(P::Amp, 1) && (at(P::RBracket, 2) || at(P::Comma, 2))))
        return true;
      int close = closingOf(0);
      return !at(P::LParen, close + 1) || !at(P::Arrow, closingOf(close + 1) + 1);
    }

    // The token that closes the bracket, parenthesis or brace at `ahead` (any kind closes any: the caller checks it),
    // -1 when a `;` or the end comes first.
    int closingOf(int ahead) const
    {
      int depth = 0;
      for (int i = ahead; pos + size_t(i) < toks.size(); ++i)
      {
        const Token& t = tok(i);
        if (t.is(P::LBracket) || t.is(P::LParen) || t.is(P::LBrace))
          ++depth;
        else if (t.is(P::RBracket) || t.is(P::RParen) || t.is(P::RBrace))
        {
          if (--depth == 0)
            return i;
        }
        else if (t.is(P::Semi) && depth <= 1)
          return -1;
      }
      return -1;
    }

    // A builtin type, `decltype(...)` or `typename X::Y` after `(T)` (a functional cast or brace
    // initialisation: `(S64)char(7)`, `(S64)decltype(a)(10)`), or `alignof`, `noexcept`, `typeid`:
    // no parenthesised expression can be followed by one, so `(T)` casts what it starts.
    bool startsTypeOperand() const
    {
      if (!at(TokenKind::Keyword))
        return false;
      switch (Kw(tok().id))
      {
        case Kw::bool_: case Kw::char_: case Kw::char8_t_: case Kw::char16_t_: case Kw::char32_t_: case Kw::wchar_t_:
        case Kw::short_: case Kw::int_: case Kw::long_: case Kw::signed_: case Kw::unsigned_: case Kw::float_:
        case Kw::double_: case Kw::decltype_: case Kw::typename_: case Kw::alignof_: case Kw::noexcept_: case Kw::typeid_:
          return true;
        default:
          return false;
      }
    }

    // `offsetof(T, member)` (C's macro, from <cstddef>): read as what it expands to, the address of
    // the member in a T at address 0 as a size_t, `size_t(&((T*)nullptr)->member)`. The member may
    // be a path, `a.b[2]`. A union member of an unnamed type, `offsetof(struct cD, u)`, works too.
    // `__builtin_offsetof(T, member)`, what C's offsetof is in stddef.h (clang's and GCC's), the same, in
    // kpp and in C headers' functions (winnt.h's FIELD_OFFSET, which its inline NtCurrentTeb calls).
    Expr* parseOffsetof(uint32_t start)
    {
      advance(); // offsetof
      expect(P::LParen, "expected '('");
      Type* t = parseType();
      if (!t)
      {
        error("expected a type in offsetof");
        return node<ErrorExpr>(start);
      }
      expect(P::Comma, "expected ',' in offsetof");
      PointerType* pointer = node<PointerType>(t->token);
      pointer->pointee = t;
      LiteralExpr* null = node<LiteralExpr>(start);
      null->literalKind = TokenKind::Keyword;
      null->keyword = Kw::nullptr_;
      CastExpr* object = node<CastExpr>(start);
      object->type = pointer;
      object->operand = null;
      Expr* path = object;
      P op = P::Arrow;
      for (;;)
      {
        if (!atIdent())
        {
          error("expected a member name in offsetof");
          return node<ErrorExpr>(start);
        }
        MemberExpr* m = node<MemberExpr>(pos);
        m->base = path;
        m->op = op;
        NamePart part;
        part.symbol = tok().id;
        std::vector<NamePart> parts{part};
        m->member.parts = makeSpanOf(parts);
        advance();
        path = m;
        while (at(P::LBracket))
        {
          IndexExpr* index = node<IndexExpr>(pos);
          advance();
          index->base = path;
          size_t mark = scratch.size();
          scratch.push_back(parseExpression());
          index->args = makeSpan<Expr*>(mark);
          expect(P::RBracket, "expected ']'");
          path = index;
        }
        if (!accept(P::Dot))
          break;
        op = P::Dot;
      }
      expect(P::RParen, "expected ')' after offsetof");
      UnaryExpr* address = node<UnaryExpr>(start);
      address->op = uint32_t(P::Amp);
      address->isKeyword = false;
      address->postfix = false;
      address->ofOffsetof = true;
      address->operand = path;
      BuiltinType* size = node<BuiltinType>(start);
      size->keyword = Kw::int_;
      size->longCount = 2;
      size->isUnsigned = true;
      CastExpr* result = node<CastExpr>(start);
      result->type = size;
      result->operand = address;
      return result;
    }

    // `va_arg(list, T)` in a function defined with `...` (C's macro): a call of va_arg whose second
    // argument is `sizeof(T)`, which carries the type (an argument cannot be a type otherwise);
    // the resolver types the call as T, the code generator reads the next argument.
    Expr* parseVaArg(uint32_t start)
    {
      CallExpr* c = node<CallExpr>(start);
      NameExpr* callee = node<NameExpr>(start);
      parseQualifiedName(callee->name, false);
      c->callee = callee;
      expect(P::LParen, "expected '('");
      size_t mark = scratch.size();
      scratch.push_back(parseAssignment());
      expect(P::Comma, "expected ',' in va_arg");
      SizeofExpr* type = node<SizeofExpr>(pos);
      type->sizeofKind = Kw::sizeof_;
      type->type = parseType();
      if (!type->type)
        error("expected a type in va_arg");
      scratch.push_back(type);
      c->args = makeSpan<Expr*>(mark);
      expect(P::RParen, "expected ')' after va_arg");
      return c;
    }

    Expr* parseNew(uint32_t start)
    {
      advance();
      NewExpr* n = node<NewExpr>(start);
      size_t mark = scratch.size();
      if (at(P::LParen))
      {
        // Placement or parenthesised type.
        uint32_t save = pos;
        uint32_t nodes = out.nodeCount;
        advance();
        Type* t = parseType();
        // `new (T);`, which nothing that could be the type follows: C++'s new of T (in kpp the parentheses hold a place). Until
        // 2026-12-22 "expected type after new", ControlRigProfiling.cpp's `FCounterTree* Child = new(FCounterTree);`.
        if (t && !isKpp() && !inRecovery && at(P::RParen) &&
            (at(P::Semi, 1) || at(P::Comma, 1) || at(P::RParen, 1) || at(P::RBrace, 1) || at(P::RBracket, 1) || at(P::Colon, 1)))
        {
          advance();
          n->type = t;
          return n;
        }
        restore(save);
        out.nodeCount = nodes;
        scratch.resize(mark);
        advance();
        parseExpressionList(P::RParen);
        n->placement = makeSpan<Expr*>(mark);
        expect(P::RParen, "expected ')' after placement arguments");
      }
      if (at(P::LParen))
      {
        advance();
        n->type = parseType();
        expect(P::RParen, "expected ')' after new type");
      }
      else
        n->type = parseType();
      if (!n->type)
      {
        error("expected type after new");
        return n;
      }
      n->type = parseArraySuffixes(n->type);
      mark = scratch.size();
      if (accept(P::LParen))
      {
        n->parenthesized = true;
        parseExpressionList(P::RParen);
        n->args = makeSpan<Expr*>(mark);
        expect(P::RParen, "expected ')' after new arguments");
      }
      else if (at(P::LBrace))
      {
        scratch.push_back(parseBraceInit());
        n->args = makeSpan<Expr*>(mark);
        n->braced = true;
      }
      return n;
    }

    Expr* parsePrimary()
    {
      uint32_t start = pos;
      // `caller.line()` in a parameter's default argument: the call site's location (CallerExpr::part).
      if (inDefaultArgument && atIdent(kwCaller) && at(P::Dot, 1))
      {
        noteWord(pos);
        CallerExpr* c = node<CallerExpr>(start);
        c->part = true;
        advance();
        return c;
      }
      if (atDescriptorType() && (at(P::LParen, 3) || at(P::LBrace, 3) || (at(P::ColonColon, 3) && atIdent(4))))
        return parseTypeAsExpr(start); // `a.type()`: a value of the descriptor's type; `a.type::baseID`, a member of it
      // `__func__` (and MSVC's `__FUNCTION__`) in a function body: its name as a string, nameof of
      // the function (C++'s [dcl.fct.def.general] 8; a constructor's is its class's name, functionNameText).
      if (atIdent() && (spelling() == "__func__" || spelling() == "__FUNCTION__") && currentParent && currentParent->kind == NodeKind::FunctionDecl)
      {
        uint32_t text = functionNameText(static_cast<FunctionDecl*>(currentParent));
        if (text != UINT32_MAX)
        {
          NameofExpr* n = node<NameofExpr>(start);
          n->operand = nullptr;
          n->text = text;
          advance();
          return n;
        }
      }
      // GCC's and clang's `__PRETTY_FUNCTION__` in a function body: the function's signature as clang writes it, which the
      // walk of each instance writes (NameofExpr::pretty, Walker::prettyFunctionText). Until 2026-12-19 it was not declared
      // (Blender's lemon: LEMON_ASSERT's `LEMON_ASSERT_HANDLER(..., (__PRETTY_FUNCTION__), ...)`, 18 errors).
      if (atIdent() && spelling() == "__PRETTY_FUNCTION__" && currentParent && currentParent->kind == NodeKind::FunctionDecl)
      {
        NameofExpr* n = node<NameofExpr>(start);
        n->operand = nullptr;
        n->pretty = static_cast<FunctionDecl*>(currentParent);
        if (lambdaBodyOf == currentParent)
        {
          n->lambda = lambdaNow;
          n->nestedLambda = lambdaInLambda;
        }
        advance();
        return n;
      }
      if (inTest && !roles && (atIdent(kwRequireThrows) || atIdent(kwCheckThrows)) && at(P::Less, 1))
      {
        noteWord(pos);
        spliceThrows();
      }
      if (atIdent(kwKppText) && atIdent(1))
      {
        // `__kpp_text X`, which only the parser writes (synthesize): X's spelling as a string literal.
        NameofExpr* n = node<NameofExpr>(start);
        n->operand = nullptr;
        n->text = tok(1).id;
        advance();
        advance();
        return n;
      }
      if (atIdent(kwQualifiedNameof) && at(P::LParen, 1))
      {
        // `qualifiednameof(T)`: the type (or an expression's type) as kpp source names it from anywhere, a string
        // literal (design.md 8.3). Read as typeid's operand is; typed and spelled as typeid's type is.
        noteWord(pos);
        TypeidExpr* t = node<TypeidExpr>(start);
        t->qualifiedName = true;
        advance();
        advance();
        uint32_t save = pos;
        Type* ty = parseType();
        if (ty && at(P::RParen))
          t->operand = ty;
        else
        {
          restore(save);
          t->operand = parseExpression();
        }
        expect(P::RParen, "expected ')' after qualifiednameof");
        return t;
      }
      if (atIdent(kwNameof) && at(P::LParen, 1))
      {
        noteWord(pos);
        NameofExpr* n = node<NameofExpr>(start);
        advance();
        advance();
        n->operand = parseExpression();
        expect(P::RParen, "expected ')' after nameof");
        n->text = nameofText(n->operand);
        return n;
      }
      switch (tok().getKind())
      {
        case TokenKind::Number:
        case TokenKind::Char:
        {
          LiteralExpr* l = node<LiteralExpr>(start);
          l->literalKind = tok().getKind();
          l->keyword = Kw::Count;
          advance();
          return userLiteral(l, start);
        }
        case TokenKind::String:
        {
          LiteralExpr* l = node<LiteralExpr>(start);
          l->literalKind = TokenKind::String;
          l->keyword = Kw::Count;
          while (at(TokenKind::String) || (atPastedName() && !(isKpp() && at(P::LParen, 1)) && !at(P::ColonColon, 1) && !userSuffixAhead()))
          {
            // In kpp only literals concatenate: `"a" NAME "b"` with NAME a string constant is C's
            // macro pasting (valid in the C++ the converter reads), whose pieces the literal would lose.
            if (!at(TokenKind::String) && isKpp())
              error("a name next to a string literal (only string literals concatenate)");
            advance();
            skipPastedMacroArguments();
          }
          return standardLiteral(l, start);
        }
        case TokenKind::Keyword:
          switch (Kw(tok().id))
          {
            case Kw::true_: case Kw::false_: case Kw::nullptr_:
            {
              LiteralExpr* l = node<LiteralExpr>(start);
              l->literalKind = TokenKind::Keyword;
              l->keyword = Kw(tok().id);
              advance();
              return l;
            }
            case Kw::this_:
            {
              advance();
              ThisExpr* t = node<ThisExpr>(start);
              if (!thisIsObject())
                return t;
              // `this` is the object (design.md 23d): an implicit `*this` around C++'s pointer, so that
              // what reads it (the walk, constant evaluation, codegen) sees what `*this` gives it.
              t->form = 1;
              UnaryExpr* u = node<UnaryExpr>(start);
              u->op = uint32_t(P::Star);
              u->isKeyword = false;
              u->postfix = false;
              u->implicitThis = true;
              u->operand = t;
              return u;
            }
            case Kw::typeid_:
            {
              advance();
              TypeidExpr* t = node<TypeidExpr>(start);
              expect(P::LParen, "expected '('");
              uint32_t save = pos;
              Type* ty = parseType();
              if (ty && at(P::RParen))
                t->operand = ty;
              else
              {
                restore(save);
                t->operand = parseExpression();
              }
              expect(P::RParen, "expected ')'");
              return t;
            }
            case Kw::typename_:
            case Kw::decltype_:
            case Kw::struct_:
            case Kw::class_:
            case Kw::union_:
            case Kw::enum_:
              return parseTypeAsExpr(start);
            case Kw::const_:
            case Kw::volatile_:
              if (!isKpp())
                return parseTypeAsExpr(start); // a macro's type argument in the C or C++ the converter reads: SDL's
                                               // `SDL_stack_alloc(const char *, n)`
              error("unexpected keyword in expression");
              return node<ErrorExpr>(start);
            case Kw::operator_:
              return parseNameExpr(start); // `operator==(l, r)`: the operator function by name
            default:
              if (isBuiltinTypeKeyword(Kw(tok().id)))
                return parseTypeAsExpr(start);
              error("unexpected keyword in expression");
              return node<ErrorExpr>(start);
          }
        case TokenKind::Identifier:
          if (at(P::LParen, 1) && (spelling() == "__builtin_offsetof" || (!isC() && spelling() == "offsetof")))
            return parseOffsetof(start);
          if (at(P::LParen, 1) && !isC() && spelling() == "va_arg")
            return parseVaArg(start);
          return parseNameExpr(start);
        case TokenKind::Punctuator:
          if (at(P::LParen))
          {
            advance();
            ParenExpr* p = node<ParenExpr>(start);
            p->inner = parseExpression();
            expect(P::RParen, "expected ')'");
            return p;
          }
          if (at(P::LBracket))
            return parseLambda(start);
          if (at(P::LBrace))
            return parseBraceInit();
          if (at(P::ColonColon))
            return parseNameExpr(start);
          break;
        default:
          break;
      }
      error("expected expression");
      return node<ErrorExpr>(start);
    }

    // `int(x)`, `typename T::type{...}`, `decltype(x)::f()`, `Foo<T>::bar` where the name is a type-ish keyword.
    Expr* parseTypeAsExpr(uint32_t start)
    {
      // `decltype(p)::size * 1000`: a decltype's member in an expression is a value's name, and the `*`, `&` or `...` after
      // it the expression's, not a pointer's, reference's or pack's (until 2026-12-01 "a type where a value is expected").
      Restore<int> bareRestore(bareTypeDepth);
      if (at(Kw::decltype_))
        bareTypeDepth = depth + 1;
      Type* t = parseType();
      if (!t)
      {
        error("expected type");
        return node<ErrorExpr>(start);
      }
      // `decltype(s)::g()`: the name may be a function's, which only lookup tells, as `S::g()`.
      if (at(P::LParen) && t->kind == NodeKind::NamedType && static_cast<NamedType*>(t)->name.typeQualifier)
      {
        NameExpr* n = node<NameExpr>(start);
        n->name = static_cast<NamedType*>(t)->name;
        return n;
      }
      if (at(P::LParen) || at(P::LBrace))
      {
        FunctionalCastExpr* c = node<FunctionalCastExpr>(start);
        c->type = t;
        c->braced = at(P::LBrace);
        size_t mark = scratch.size();
        if (c->braced)
          scratch.push_back(parseBraceInit());
        else
        {
          advance();
          parseExpressionList(P::RParen);
          expect(P::RParen, "expected ')'");
        }
        c->args = makeSpan<Expr*>(mark);
        return c;
      }
      if (at(P::ColonColon))
      {
        // decltype(x)::member
        advance();
        NameExpr* n = node<NameExpr>(start);
        parseQualifiedName(n->name, false);
        if (t->kind == NodeKind::DecltypeType)
          n->name.typeQualifier = t;
        return n;
      }
      // A type where an expression was expected (e.g. in a macro argument). Represent as a name.
      NameExpr* n = node<NameExpr>(start);
      if (t->kind == NodeKind::NamedType)
        n->name = static_cast<NamedType*>(t)->name;
      else if (isKpp())
        error("a type where a value is expected: `T x(...)` in a body is a variable, a body declares no function (design.md 22)");
      return n;
    }

    Expr* parseNameExpr(uint32_t start)
    {
      NameExpr* n = node<NameExpr>(start);
      if (!parseQualifiedName(n->name, false))
      {
        error("expected name");
        return node<ErrorExpr>(start);
      }
      if (at(TokenKind::String) && n->name.parts.size() == 1 && (isAllCaps(spelling(toks[start])) || dialect == Dialect::Cpp))
      {
        if (isKpp())
          error("a name next to a string literal (only string literals concatenate)"); // `NAME "b"`, as above
        LiteralExpr* l = node<LiteralExpr>(start);
        l->literalKind = TokenKind::String;
        l->keyword = Kw::Count;
        while (at(TokenKind::String) || (atPastedName() && !(isKpp() && at(P::LParen, 1)) && !at(P::ColonColon, 1)))
        {
          advance();
          skipPastedMacroArguments();
        }
        return l;
      }
      // In the C or C++ the converter reads, names in capitals side by side are a string's pieces too, macros of literals
      // (SDL's shader sources, `PALETTE_SHADER_PROLOGUE PALETTE_SHADER_FUNCTIONS "\n" ...`, and
      // `YUV_SHADER_PROLOGUE NV12_RA_SHADER_BODY;`): no other expression has two names side by side. Without a literal
      // among them, only before what ends an expression (`if (Type name = value)` declares).
      if (!isKpp() && n->name.parts.size() == 1 && isAllCaps(spelling(toks[start])) && atMacroName() && !at(P::LParen, 1) &&
          !at(P::ColonColon, 1))
      {
        int ahead = 0;
        bool literal = false;
        for (;; ++ahead)
          if (at(TokenKind::String, ahead))
            literal = true;
          else if (!atMacroName(ahead) || at(P::LParen, ahead + 1) || at(P::ColonColon, ahead + 1))
            break;
        if (literal || at(P::Semi, ahead) || at(P::Comma, ahead) || at(P::RParen, ahead) || at(P::RBrace, ahead) ||
            at(P::RBracket, ahead))
        {
          LiteralExpr* l = node<LiteralExpr>(start);
          l->literalKind = TokenKind::String;
          l->keyword = Kw::Count;
          for (int k = 0; k < ahead; ++k)
            advance();
          return l;
        }
      }
      // `Name{...}` is a braced functional cast / aggregate construction (not at a requires clause's own level,
      // where the brace after the constraint opens the function's body: castsHere); in a template
      // argument too (`scaled<Fixed{3, 14}>()`, a class-type template argument).
      if (at(P::LBrace) && castsHere())
      {
        // Distinguish from a block starting after an expression statement: only at expression
        // positions where '{' cannot start a statement. The caller contexts (arguments,
        // initializers, return) are the common ones; `Foo{}` as a statement start is rare.
        FunctionalCastExpr* c = node<FunctionalCastExpr>(start);
        NamedType* t = node<NamedType>(start);
        t->name = n->name;
        c->type = t;
        c->braced = true;
        size_t mark = scratch.size();
        scratch.push_back(parseBraceInit());
        c->args = makeSpan<Expr*>(mark);
        return c;
      }
      return n;
    }

    // `auto` (also under const, references, pointers, a member pointer's member type, a pack, an array's elements, a function's
    // result) in a parameter type.
    static bool mentionsAuto(const Type* t)
    {
      for (;;)
      {
        if (!t)
          return false;
        switch (t->kind)
        {
          case NodeKind::AutoType: return true;
          case NodeKind::ConstType: t = static_cast<const ConstType*>(t)->inner; break;
          case NodeKind::PointerType: t = static_cast<const PointerType*>(t)->pointee; break;
          case NodeKind::LRefType: t = static_cast<const LRefType*>(t)->referenced; break;
          case NodeKind::RRefType: t = static_cast<const RRefType*>(t)->referenced; break;
          case NodeKind::PackType: t = static_cast<const PackType*>(t)->pattern; break;
          case NodeKind::MemberPointerType: t = static_cast<const MemberPointerType*>(t)->pointee; break;
          case NodeKind::ArrayType: t = static_cast<const ArrayType*>(t)->element; break;
          case NodeKind::FunctionType: t = static_cast<const FunctionType*>(t)->result; break;
          default: return false;
        }
      }
    }

    // The `auto` in a parameter type (mentionsAuto's), or null.
    static AutoType* autoIn(Type* t)
    {
      for (;;)
      {
        if (!t)
          return nullptr;
        switch (t->kind)
        {
          case NodeKind::AutoType: return static_cast<AutoType*>(t);
          case NodeKind::ConstType: t = static_cast<ConstType*>(t)->inner; break;
          case NodeKind::PointerType: t = static_cast<PointerType*>(t)->pointee; break;
          case NodeKind::LRefType: t = static_cast<LRefType*>(t)->referenced; break;
          case NodeKind::RRefType: t = static_cast<RRefType*>(t)->referenced; break;
          case NodeKind::PackType: t = static_cast<PackType*>(t)->pattern; break;
          case NodeKind::MemberPointerType: t = static_cast<MemberPointerType*>(t)->pointee; break;
          case NodeKind::ArrayType: t = static_cast<ArrayType*>(t)->element; break;
          case NodeKind::FunctionType: t = static_cast<FunctionType*>(t)->result; break;
          default: return nullptr;
        }
      }
    }

    // The same type with its `auto` replaced (in place) by the given type.
    static Type* replaceAuto(Type* t, Type* with)
    {
      if (!t)
        return t;
      switch (t->kind)
      {
        case NodeKind::AutoType: return with;
        case NodeKind::ConstType: { auto* c = static_cast<ConstType*>(t); c->inner = replaceAuto(c->inner, with); return t; }
        case NodeKind::PointerType: { auto* p = static_cast<PointerType*>(t); p->pointee = replaceAuto(p->pointee, with); return t; }
        case NodeKind::LRefType: { auto* r = static_cast<LRefType*>(t); r->referenced = replaceAuto(r->referenced, with); return t; }
        case NodeKind::RRefType: { auto* r = static_cast<RRefType*>(t); r->referenced = replaceAuto(r->referenced, with); return t; }
        case NodeKind::PackType: { auto* p = static_cast<PackType*>(t); p->pattern = replaceAuto(p->pattern, with); return t; }
        case NodeKind::MemberPointerType: { auto* m = static_cast<MemberPointerType*>(t); m->pointee = replaceAuto(m->pointee, with); return t; }
        case NodeKind::ArrayType: { auto* a = static_cast<ArrayType*>(t); a->element = replaceAuto(a->element, with); return t; }
        case NodeKind::FunctionType: { auto* f = static_cast<FunctionType*>(t); f->result = replaceAuto(f->result, with); return t; }
        default: return t;
      }
    }

    // t, the declarator operators of a parenthesised declarator (`&`, `*`, `const`) around base,
    // with base replaced by newBase (in place).
    static Type* rebase(Type* t, Type* base, Type* newBase)
    {
      if (!t || t == base)
        return newBase;
      switch (t->kind)
      {
        case NodeKind::PointerType: { auto* p = static_cast<PointerType*>(t); p->pointee = rebase(p->pointee, base, newBase); return t; }
        case NodeKind::LRefType: { auto* r = static_cast<LRefType*>(t); r->referenced = rebase(r->referenced, base, newBase); return t; }
        case NodeKind::RRefType: { auto* r = static_cast<RRefType*>(t); r->referenced = rebase(r->referenced, base, newBase); return t; }
        case NodeKind::ConstType: { auto* c = static_cast<ConstType*>(t); c->inner = rebase(c->inner, base, newBase); return t; }
        case NodeKind::ArrayType: { auto* a = static_cast<ArrayType*>(t); a->element = rebase(a->element, base, newBase); return t; }
        case NodeKind::MemberPointerType: { auto* m = static_cast<MemberPointerType*>(t); m->pointee = rebase(m->pointee, base, newBase); return t; }
        case NodeKind::FunctionType: { auto* f = static_cast<FunctionType*>(t); f->result = rebase(f->result, base, newBase); return t; }
        default: return t;
      }
    }

    // d's template parameters, each of which knows its template (TemplateParamDecl::of), a template template parameter's own
    // included.
    static void setTemplateParams(Decl* d, Span<Decl*> params)
    {
      d->templateParams = params;
      setTemplate(params, d);
    }

    static void setTemplate(Span<Decl*> params, Decl* d)
    {
      for (Decl* p : params)
      {
        static_cast<TemplateParamDecl*>(p)->of = d;
        setTemplate(static_cast<TemplateParamDecl*>(p)->innerParams, d);
      }
    }

    // `auto` in a parameter's type (`const auto& x`, `auto C::*... members`): each such
    // parameter gets an invented type parameter, appended to templateParams, named in place of
    // the `auto` (a generic lambda's parameters, C++20's abbreviated function templates).
    // Returns whether any was invented.
    bool inventAutoParams(Span<Decl*> params, std::vector<Decl*>& templateParams)
    {
      bool any = false;
      for (Decl* pd : params)
      {
        auto* p = static_cast<ParamDecl*>(pd);
        if (!mentionsAuto(p->type))
          continue;
        TemplateParamDecl* tp = decl<TemplateParamDecl>(p->type->token);
        tp->isType = true;
        tp->isPack = p->isPack;
        if (AutoType* a = autoIn(p->type); a && a->constraint)
          tp->valueType = a->constraint; // `Integral auto x`: `template<Integral T>`'s constraint
        tp->name = symbols.intern("__auto_" + std::to_string(numberingFunction ? unitAutoBase + unitAutos++ : autoCount++));
        NamedType* named = node<NamedType>(p->type->token);
        NamePart part;
        part.symbol = tp->name;
        named->name.parts = makeSpanOf(std::vector<NamePart>{part});
        p->type = replaceAuto(p->type, named);
        templateParams.push_back(tp);
        any = true;
      }
      return any;
    }

    Expr* parseLambda(uint32_t start)
    {
      // (the declarations of its body are not the one whose initializer it stands in: until 2026-12-23 they took that one's
      // alignment away, and `alignas(128) const Table table = [] { ... }();` had its type's, silently)
      const MarksOfItsOwn marks(*this);
      GreaterAllowed greater(noGreater);
      LambdaExpr* l = node<LambdaExpr>(start);
      expect(P::LBracket, "expected '['");
      std::vector<LambdaCapture> captures;
      while (!at(P::RBracket) && !at(TokenKind::End))
      {
        LambdaCapture cap{};
        if (at(P::Amp) && (at(P::Comma, 1) || at(P::RBracket, 1)))
        {
          advance();
          l->defaultCapture = 2;
        }
        else if (at(P::Assign) && (at(P::Comma, 1) || at(P::RBracket, 1)))
        {
          advance();
          l->defaultCapture = 1;
        }
        else if (at(Kw::this_))
        {
          if (thisIsObject())
            error("this is a reference: a capture of the object by reference is `&this`, a copy `[copy = this]` (design.md 23d): write `&this`, not `this`");
          advance();
          cap.isThis = true;
          captures.push_back(cap);
        }
        else if (at(P::Amp) && at(Kw::this_, 1))
        {
          // `[&this]`: the object by reference, which is what C++'s `[this]` captures (design.md 23d)
          if (!thisIsObject() && !roles) // (format mode reads a program of either kind)
            error("`[&this]` captures the object where `this` is a reference (--this-reference, design.md 23d); here `this` is the pointer: capture `this`");
          advance();
          advance();
          cap.isThis = true;
          captures.push_back(cap);
        }
        else if (at(P::Star) && at(Kw::this_, 1))
        {
          // `[*this]` (C++17): a copy of the object, which kpp does not make yet; an error, never the
          // `[this]` it was read as until 2026-11-05 (a later change to the object showed through).
          error("a capture of *this by copy is not supported yet: capture this, or the members the lambda needs by name");
          advance();
          advance();
          cap.isThis = true;
          captures.push_back(cap);
        }
        else
        {
          cap.byRef = accept(P::Amp);
          uint32_t ellipsisToken = pos;
          cap.isPack = accept(P::Ellipsis); // `[...w = e]`, `[&...w = e]`: an init-capture pack
          if (!atIdent())
          {
            error("expected a capture");
            break;
          }
          uint32_t nameToken = pos;
          cap.symbol = tok().id;
          advance();
          cap.expandsPack = accept(P::Ellipsis);
          bool braced = false, parenthesized = false;
          if (accept(P::Assign))
            cap.init = parseAssignment();
          else if (at(P::LBrace))
          {
            BraceInitExpr* list = parseBraceInit();
            list->direct = true;
            cap.init = list;
            braced = true;
          }
          else if (accept(P::LParen))
          {
            cap.init = parseExpression();
            parenthesized = true;
            expect(P::RParen, "expected ')'");
          }
          if (cap.isPack && !cap.init)
            error("an init-capture pack takes an initializer: [...name = pattern]");
          if (cap.isPack && cap.init)
          {
            // Its initializer is the pattern's expansion, one value for each element of the packs it
            // names: the variable is a pack of them, as a parameter pack is (the walk types it so).
            UnaryExpr* u = node<UnaryExpr>(ellipsisToken);
            u->operand = cap.init;
            u->op = uint32_t(P::Ellipsis);
            u->isKeyword = false;
            u->postfix = true;
            cap.init = u;
          }
          if (cap.init)
          {
            // An init-capture declares a variable of the closure: `auto x = expr;` in effect, `[&x = expr]` `auto& x = expr;`.
            // (Until 2026-12-22 `auto` too, so `[&w = number]() { w = 7; }` wrote a const number, silently.)
            auto* v = decl<VariableDecl>(nameToken);
            v->type = node<AutoType>(nameToken);
            if (cap.byRef)
            {
              LRefType* reference = node<LRefType>(nameToken);
              reference->referenced = v->type;
              v->type = reference;
            }
            NamePart part;
            part.symbol = cap.symbol;
            v->name.parts = makeSpanOf(std::vector<NamePart>{part});
            v->init = cap.init;
            v->bracedInit = braced;
            v->parenthesizedInit = parenthesized;
            cap.decl = v;
          }
          captures.push_back(cap);
        }
        if (!accept(P::Comma))
          break;
      }
      expect(P::RBracket, "expected ']' after captures");
      l->captures = makeSpanOf(captures);
      // The closure type: a synthetic class with a unique name, never indexed as a declaration.
      // Named by a tag and the lambda's number (`__lambda_6c1f0e2a_0`): in a function at file or class
      // level, the function's tag and its number in it (beginNumbering), else its file's tag and its
      // number among its file's others; the same in every run, wherever the sources are and whatever
      // files come before it (ParsedFile::lambdaTag).
      FunctionDecl* around = currentParent && currentParent->kind == NodeKind::FunctionDecl ? static_cast<FunctionDecl*>(currentParent) : nullptr;
      const bool typesAround = around && around->declaresTypes;
      ClassDecl* closure = decl<ClassDecl>(start);
      const uint32_t typesBefore = --typesMade; // (nor is a closure one that is written)
      if (around)
        around->declaresTypes = typesAround; // (no name finds a closure: the index has none to give a scope)
      closure->keyword = Kw::struct_;
      NamePart part;
      char tag[16];
      if (numberingFunction)
        snprintf(tag, sizeof tag, "%08x", numberingFunction->numberingTag);
      else
        snprintf(tag, sizeof tag, out.lambdaTag ? "%08x" : "%u", out.lambdaTag ? out.lambdaTag : out.index);
      part.symbol = symbols.intern("__lambda_" + std::string(tag) + "_" + std::to_string(numberingFunction ? unitLambdas++ : lambdaCount++));
      closure->name.parts = makeSpanOf(std::vector<NamePart>{part});
      closure->isClosure = true;
      closure->lambda = l;
      l->closure = closure;
      if (at(P::Less))
      {
        noteRole(pos, FormatTemplateOpen);
        const uint32_t headerAt = pos;
        advance();
        size_t mark = scratch.size();
        while (!at(P::Greater) && !at(TokenKind::End))
        {
          Decl* p = parseTemplateParam();
          if (!p)
            break;
          scratch.push_back(p);
          if (!accept(P::Comma))
            break;
        }
        l->templateParams = makeSpan<Decl*>(mark);
        if (!l->templateParams.empty())
          out.templateLambdas.push_back(l); // (`[]<u32 N>`: N a constant, which the resolver tells: ParsedFile::templateLambdas)
        noteRole(pos, FormatTemplateClose);
        const uint32_t closeAt = pos;
        if (acceptTemplateClose() && dialect == Dialect::Cpp)
          out.templateLists.push_back({headerAt, closeAt, false});
        if (at(Kw::requires_))
        {
          advance();
          l->requiresClause = parseRequiresClause(true);
        }
      }
      // (both clauses are the call operator's, as a function template's are, finishFunction. Until 2026-12-23 the one after
      // the parameters was read and dropped, silently: `[](auto x) requires (sizeof(x) == 4) {...}` took an i64.)
      auto alsoRequires = [&](Expr* clause)
      {
        if (clause)
          l->requiresClause = l->requiresClause ? bothClauses(l->requiresClause, clause) : clause;
      };
      if (at(P::LParen))
      {
        Declarator d;
        parseFunctionSuffix(d);
        l->params = d.params;
        // A lambda has one declaration: a parameter without a default argument after one with one (not a pack) is
        // C++'s "missing default argument" ([dcl.fct.default] 4), where a function's waits for its other declarations
        // (GlobalScope::mergeDefaultArguments).
        bool defaulted = false;
        for (Decl* p : d.params)
        {
          auto* param = static_cast<ParamDecl*>(p);
          if (defaulted && !param->defaultValue && !param->isPack)
          {
            errorAt(param->token, "a parameter after one with a default argument needs one too ([dcl.fct.default] 4)");
            break;
          }
          defaulted = defaulted || param->defaultValue;
        }
        l->returnType = d.trailingReturn;
        l->isNoexcept = (d.flags & DF_Noexcept) != 0;
        l->noexceptCondition = d.noexceptCondition;
        alsoRequires(d.requiresClause);
      }
      // `auto` in a parameter makes the lambda generic: each such parameter gets an invented type
      // parameter (as C++ does) and the call operator is deduced at every call. A lambda with
      // template parameters keeps them on its closure, which its parameters belong to, so that
      // the parameters' types can see them.
      {
        std::vector<Decl*> templateParams(l->templateParams.begin(), l->templateParams.end());
        inventAutoParams(l->params, templateParams);
        if (!templateParams.empty())
        {
          if (templateParams.size() != l->templateParams.size())
            l->templateParams = makeSpanOf(templateParams);
          setTemplateParams(closure, l->templateParams);
          for (Decl* pd : l->params)
            pd->parent = closure;
        }
      }
      for (;;)
      {
        if (accept(Kw::mutable_))
        {
          l->isMutable = true; // its captures by copy writable (the walk makes them const without it)
          continue;
        }
        if (accept(Kw::constexpr_) || accept(Kw::consteval_))
          continue;
        if (at(Kw::noexcept_))
        {
          advance();
          l->isNoexcept = true;
          if (accept(P::LParen))
          {
            l->noexceptCondition = parseExpression();
            expect(P::RParen, "expected ')' after the noexcept condition");
          }
          continue;
        }
        if (at(P::Arrow))
        {
          noteRole(pos, FormatTrailingArrow);
          advance();
          l->returnType = parseType();
          continue;
        }
        if (at(Kw::requires_))
        {
          advance();
          alsoRequires(parseRequiresClause());
          continue;
        }
        skipAttributes();
        break;
      }
      adoptRequiresParams(l->requiresClause, closure);
      if (!at(P::LBrace))
      {
        error("expected lambda body");
        return l;
      }
      uint32_t bodyAt = pos;
      LocalNamesMark lambdaNames(*this);
      declareLocals(l->templateParams);
      declareLocals(l->params);
      for (const LambdaCapture& c : l->captures)
        if (c.init)
          declareLocal(c.symbol, false);
      // Written outside any function (a global's or a static member's initializer, a data member's default, a default
      // argument, a base clause), or in one of these of a function's local class or enumeration: its body's declarations and
      // its init-captures belong to a function of their own, which stands for its call operator ([expr.prim.lambda.closure] 4),
      // as those of a lambda written in a function belong to that function: its locals are what a lambda inside captures, its
      // local aliases, classes and constants what a name in it finds. Until 2026-12-01 they belonged to the declaration around
      // it (its namespace or class), so a local that a lambda inside captured was a global of its own to the code generator
      // (`[&]` read its initializer's value: 15 where C++ prints 25), and a local constant, alias or class named in the body
      // the program's of that name (`using Cell = i8;` sized as a global Cell of i64).
      Decl* aroundBody = currentParent;
      FunctionDecl* own = nullptr;
      if (!around)
      {
        own = decl<FunctionDecl>(start);
        --out.declCount; // (no declaration written)
        own->name = closure->name;
        own->lambda = l;
        own->params = l->params;
        for (const LambdaCapture& c : l->captures)
          if (c.decl)
            c.decl->parent = own;
        l->ownFunction = own;
        currentParent = own;
        lambdaFunctions.push_back(own); // (its parent: what is around the declaration it is in, for now)
      }
      // (its `__func__` is its call operator's name, functionNameText, but a local class's member's in it is its own)
      const Decl* aroundLambda = lambdaBodyOf;
      const LambdaExpr* aroundLambdaNow = lambdaNow;
      bool aroundLambdaInLambda = lambdaInLambda;
      lambdaInLambda = aroundLambda == currentParent;
      lambdaBodyOf = currentParent;
      lambdaNow = l;
      l->body = parseBlock();
      lambdaBodyOf = aroundLambda;
      lambdaNow = aroundLambdaNow;
      lambdaInLambda = aroundLambdaInLambda;
      if (own)
      {
        own->body = l->body;
        currentParent = aroundBody;
        // (one in a function's local class is reached from the function, whose body declares the class)
        if (own->declaresTypes && !insideFunction())
          out.typedLambdas.push_back(l);
      }
      if (!l->templateParams.empty() && typesMade != typesBefore)
      {
        // (what InstanceCopier::lambdaInstance copies)
        for (Decl* p : l->params)
          notePattern(p);
        notePattern(l->noexceptCondition);
        notePattern(l->requiresClause);
        notePattern(l->returnType);
        notePattern(l->body);
      }
      noteRole(bodyAt, FormatLambdaBody);
      return l;
    }

    // The chain's `?->`s nest: everything after one runs only when it was set, and gives that value,
    // else the result's default. `a?->b->c?->d` is `(a) ? ((held->b->c) ? held->d : default) : default`.
    Expr* parsePostfix(Expr* e)
    {
      size_t mark = safeHolders.size();
      e = parsePostfixChain(e);
      for (size_t i = safeHolders.size(); i-- > mark;)
      {
        ConditionalExpr* c = node<ConditionalExpr>(safeHolders[i]->token);
        c->cond = safeHolders[i];
        c->then = e;
        c->else_ = node<DefaultValueExpr>(safeHolders[i]->token);
        e = c;
      }
      safeHolders.resize(mark);
      return e;
    }

    // `a` of `a ?: b` and `a?->b`, evaluated once, and what stands for its value.
    HeldExpr* holdOperand(Expr* operand, uint32_t token)
    {
      ParenExpr* holder = node<ParenExpr>(token);
      holder->inner = operand;
      holder->holds = true;
      HeldExpr* held = node<HeldExpr>(token);
      held->holder = holder;
      return held;
    }

    Expr* parsePostfixChain(Expr* e)
    {
      uint32_t chainStart = e ? e->token : pos; // (the first token of the value a `u[]` in the chain is of)
      for (;;)
      {
        uint32_t start = pos;
        if (at(P::LParen))
        {
          if (requiresBeforeParameters && !castsHere())
            return e;
          advance();
          CallExpr* c = node<CallExpr>(start);
          c->callee = e;
          Expr* called = e; // `(o.*p)(args)`: the access of a member function that C++ allows (BinaryExpr::called)
          while (called && called->kind == NodeKind::ParenExpr)
            called = static_cast<ParenExpr*>(called)->inner;
          if (called && called->kind == NodeKind::BinaryExpr && !static_cast<BinaryExpr*>(called)->isKeyword &&
              (P(static_cast<BinaryExpr*>(called)->op) == P::DotStar || P(static_cast<BinaryExpr*>(called)->op) == P::ArrowStar))
            static_cast<BinaryExpr*>(called)->called = true;
          if (called && called->kind == NodeKind::MemberExpr)
            c->callee = called; // `(box.min)(x)` is `box.min(x)` ([expr.prim.paren]; C++ code keeps Windows' min and max macros out so)
          size_t mark = scratch.size();
          parseExpressionList(P::RParen);
          c->args = makeSpan<Expr*>(mark);
          expect(P::RParen, "expected ')' after arguments");
          e = c;
        }
        else if (at(P::LBracket) && !at(P::LBracket, 1))
        {
          advance();
          IndexExpr* i = node<IndexExpr>(start);
          i->base = e;
          size_t mark = scratch.size();
          parseExpressionList(P::RBracket);
          i->args = makeSpan<Expr*>(mark);
          expect(P::RBracket, "expected ']'");
          if (i->args.empty() && isKpp() && !roles)
            everyAlternative.push_back({chainStart, start}); // `u[]`: its statement once per alternative (parseStatement)
          e = i;
        }
        else if (at(P::Dot) || at(P::Arrow) || at(P::SafeArrow))
        {
          P op = P(tok().id);
          advance();
          if (op == P::SafeArrow && isKpp())
          {
            HeldExpr* held = holdOperand(e, start);
            safeHolders.push_back(held->holder);
            e = held;
            op = P::Arrow;
          }
          MemberExpr* m = node<MemberExpr>(start);
          m->base = e;
          m->op = op;
          if (accept(P::LBracket))
          {
            // `object.[m]`: the member a reflection descriptor names (design.md 8.3).
            m->dynamicMember = parseExpression();
            expect(P::RBracket, "expected ']' after '.['");
            e = m;
            continue;
          }
          accept(Kw::template_);
          if (at(P::Tilde) && at(Kw::decltype_, 1) && at(P::LParen, 2))
          {
            // `p->~decltype(member)()`: the destructor of the type decltype gives ([expr.prim.id.dtor]), which the walk
            // compares with the object's (Walker::checkDestroyedType).
            advance();
            DecltypeType* type = node<DecltypeType>(pos);
            advance();
            advance();
            type->expr = parseExpression();
            expect(P::RParen, "expected ')' after decltype");
            NamePart destructor;
            destructor.special = 1;
            destructor.convType = type;
            m->member.parts.data = arena.array(&destructor, 1);
            m->member.parts.count = 1;
            e = m;
            continue;
          }
          if (!parseQualifiedName(m->member, false))
          {
            error("expected member name");
            return m;
          }
          e = m;
        }
        else if (at(P::PlusPlus) || at(P::MinusMinus))
        {
          UnaryExpr* u = node<UnaryExpr>(start);
          u->operand = e;
          u->op = tok().id;
          u->isKeyword = false;
          u->postfix = true;
          advance();
          e = u;
        }
        else if (at(P::LBrace) && e->kind == NodeKind::NameExpr && false)
        {
        }
        else
          return e;
      }
    }
  public:
    uint32_t kwTest, kwCheck, kwRequire, kwMain, kwCBool, kwGnuThread, kwTestSuite, kwFile, kwLibrary, kwPackage, kwDepends, kwTags, kwKppText, kwTextSlot, kwGenerate, kwFail, kwRequireThrows, kwCheckThrows;
    bool inTest = false;      // In a test's body: check(...) and require(...) are statements.
    uint32_t forConstexprs = 0; // The `for constexpr` loops made so far (BlockStmt::noForConstexpr).
    uint32_t typesMade = 0;     // The classes and enumerations made so far, but closures (notePattern).
    bool inDefaultArgument = false; // In a parameter's default argument: `caller.line()` is the call site's.
    // The functions of the lambdas outside any function (LambdaExpr::ownFunction) made so far, until the declaration that they are
    // written in is made (adoptLambdaFunctions).
    std::vector<FunctionDecl*> lambdaFunctions;
    std::unordered_set<uint32_t> testBodies; // The '{' of the bodies spliceAround wrote around (a test's).
    ParsedFile::TestSuite* currentSuite = nullptr; // The suite being parsed (design.md 8.7).
    // In a suite's block, in roles mode too, and the parent of its own declarations there (not a namespace's in it):
    // checkNamespaceStatic's message.
    bool inSuite = false;
    const Decl* suiteParent = nullptr;
    std::unordered_set<const Decl*> staticsChecked; // The static declarations checkNamespaceStatic has seen.
    // The test-related declarations parsed so far in this file, by name (testSuffix): a count of their own, so that a test added,
    // removed or renamed leaves the others' names as they were (a compile server's build adds and removes the test alone).
    std::unordered_map<std::string, uint32_t> testNames;
    uint32_t kwThisType;
    uint32_t kwImplicit, kwFallthrough, kwBothConst, kwClassConst, kwSuper, kwAccumulate, kwImport, kwDefine, kwAssert, kwReleaseAssert, kwCaller,
             kwConditional, kwUnderscore, kwConfig, kwNameof, kwQualifiedNameof, kwCheckValid, kwCount, kwValues, kwStr, kwEnumeratorName, kwIsValid, kwTypes, kwFromStr, kwUnderlyingType, kwOptional, kwUniquePtr, kwStd, kwText, kwTag,
             kwTagField,
             kwTagMethod, kwTypeMember, kwMembers, kwOwnMembers, kwAlternatives, kwSuite, kwFlags;
    // The flags of the class spliceFlags wrote at token pendingFlagsAt, which parseClassOrElaborated gives it.
    std::vector<ClassDecl::Flag> pendingFlags;
    uint32_t pendingFlagsAt = UINT32_MAX;
    uint32_t lambdaCount = 0;        // Lambdas parsed so far in this file outside the bodies of functions at file or class level.
    uint32_t numberedTypes = 0;      // Classes and enumerations given a number so far in this file outside those (ClassDecl::number).
    FunctionDecl* numberingFunction = nullptr; // The function at file or class level whose body is parsed now (beginNumbering).
    // The function a lambda's body that the parse is in belongs to (its currentParent there): `__func__` there names the
    // lambda's call operator (functionNameText). None outside a lambda's body.
    const Decl* lambdaBodyOf = nullptr;
    // That lambda (`__PRETTY_FUNCTION__` there is its call operator's, NameofExpr::lambda), and whether it is in the body of
    // another lambda of the same function.
    const LambdaExpr* lambdaNow = nullptr;
    bool lambdaInLambda = false;
    uint32_t unitLambdas = 0, unitTypes = 0;   // Its lambdas and its numbered classes and enumerations so far.
    std::unordered_set<uint32_t> numberingTags; // The tags this file's functions have (FunctionDecl::numberingTag).
    uint32_t numberedLocals = 0;     // Static locals and `_` locals numbered so far in the function at file or class level parsed now.
    std::vector<uint32_t> numberedNames; // The names of its other locals so far (numberLocal).
    // Type parameters invented for `auto` parameters so far in this file outside the bodies of functions at file or class level
    // (`__auto_3`). One in such a body (a generic lambda's) is numbered in its function, from the file's count where the body
    // begins (unitAutoBase, unitAutos): a name no template around it has, and one that a generic lambda added to another
    // function above does not change. Until 2026-12-13 numbered in the file: a compile server keeps what such an edit only
    // moved, and a lambda in an abbreviated template below (`i32 sumWith(auto x)`, named by its instance's arguments) had
    // another name than in a build from scratch (spec kpp/server_lambda_in_a_template_keeps_its_name_after_lines_added_above).
    uint32_t autoCount = 0;
    uint32_t unitAutoBase = 0, unitAutos = 0;
    uint16_t pendingAttributes = 0;  // [[noinline]] and friends seen before the current declaration.
    uint16_t carriedAttributes = 0;  // a template's, read after its header, for the declaration that follows it
    bool attributesBeforeTest = false; // `test` stands before the declaration read next: the attributes read are its own
    uint32_t carriedFlags = 0;       // the specifiers after a template's header (parseTemplate), for that declaration's checks
    uint8_t pendingPack = 0;         // __kpp_pack(n) after `struct` (C), [[packed(N)]] (kpp): the next class's ClassDecl::pack.
    uint32_t pendingPackAt = UINT32_MAX; // where a [[packed(N)]] not yet given to its class is
    uint32_t pendingDeprecation = UINT32_MAX; // [[deprecated("why")]]: why's token

    // A name the language itself means as the library's (`T^`'s UniquePtr, fromStr's Optional): `std::X`, written
    // ::-global by the caller, so that a program's own X never changes what it means.
    Span<NamePart> libraryNameParts(const NamePart& part)
    {
      NamePart scope;
      scope.symbol = kwStd;
      return makeSpanOf(std::vector<NamePart>{scope, part});
    }

    // A [[deprecated]] declaration (its attribute pending): recorded with its reason for the warnings.
    void noteDeprecation(Decl* d)
    {
      if (pendingAttributes & ATTR_Deprecated)
        out.deprecations.push_back({d, pendingDeprecation});
      pendingDeprecation = UINT32_MAX;
    }
    bool sawVectorSize = false;      // C: `__attribute__((__vector_size__(N)))` seen since the last declaration (pushDecl).
    bool pendingConst = false;       // `const static int x`: the const read among the specifiers, applied to the type that follows.
    bool pendingVolatile = false;    // `volatile static float f`: the volatile read among the specifiers, as pendingConst.
    Expr* pendingAlignment = nullptr; // alignas(N) seen before the current class.
    // GCC's packed and aligned attributes (parseGnuAttributes) of the declaration being read, as clang reads them: after a
    // class's keyword or closing brace the class's; before its keyword its declarators' (packed is then ignored); in a
    // declarator (after its name, its bounds) that declarator's own (Declarator::gnuAlignment, gnuPacked); before the first
    // declarator every declarator's. A data member takes packed (pushDecl), a typedef cannot take an alignment of its own.
    bool pendingGnuPacked = false;
    Expr* pendingGnuAlignment = nullptr;
    bool pendingGnuMode = false; // GCC's mode attribute in the declaration (pushDecl)
    bool pendingGnuModeEightBytes = false; // and whether its mode is 8 bytes on every target
    uint32_t pendingGnuTarget = UINT32_MAX; // GCC's target attribute in the declaration, its text interned (finishFunction)
    bool pendingGnuReturnsTwice = false; // GCC's returns_twice attribute in the declaration (finishFunction)
    bool pendingGnuConstructor = false; // GCC's constructor attribute in the declaration (finishFunction)
    bool pendingGnuWeak = false; // GCC's weak attribute in it (finishFunction, pushDecl); a declarator's own: Declarator::gnuWeak
    // The attributes and the alignment of the declaration being read, put aside while another one is read inside it (a parameter,
    // a lambda's body), which starts with none, and set back after it.
    struct MarksOfItsOwn
    {
      Restore<uint16_t> attributes;
      Restore<uint32_t> deprecation;
      Restore<Expr*> alignment, gnuAlignment;
      Restore<bool> gnuPacked, gnuMode;
      Restore<uint32_t> gnuTarget;
      Restore<bool> gnuReturnsTwice, gnuConstructor, gnuWeak;

      explicit MarksOfItsOwn(Parser& p) :
          attributes(p.pendingAttributes), deprecation(p.pendingDeprecation), alignment(p.pendingAlignment), gnuAlignment(p.pendingGnuAlignment),
          gnuPacked(p.pendingGnuPacked), gnuMode(p.pendingGnuMode), gnuTarget(p.pendingGnuTarget), gnuReturnsTwice(p.pendingGnuReturnsTwice),
          gnuConstructor(p.pendingGnuConstructor), gnuWeak(p.pendingGnuWeak)
      {
        p.pendingAttributes = 0;
        p.pendingDeprecation = UINT32_MAX;
        p.pendingAlignment = p.pendingGnuAlignment = nullptr;
        p.pendingGnuPacked = p.pendingGnuMode = p.pendingGnuReturnsTwice = p.pendingGnuConstructor = p.pendingGnuWeak = false;
        p.pendingGnuTarget = UINT32_MAX;
      }
    };
    Expr* pendingCondition = nullptr; // conditional(expr) seen in the current specifiers.
    std::vector<uint32_t> overrideConditions; // the `override` of each `override(expr)` that is no member function's yet (finishFunction)
    Expr* pendingExplicitCondition = nullptr; // explicit(expr) seen in the current specifiers.
    uint32_t pendingConversionMark = UINT32_MAX; // the token of the `explicit` or `implicit` seen in them
  private:
    std::vector<Token>& toks;
    const char* text;
    SymbolTable& symbols;
    ParsedFile& out;
    int enumBodies = 0; // the enum bodies the parse is in (thisIsObject)
    Arena& arena;
    uint32_t pos = 0;
    std::vector<Node*> scratch;
    Decl* currentParent = nullptr;
    uint32_t currentClassName = UINT32_MAX;
    Access currentAccess = Access::Default;
    // The audience of the class's label read last, `private(package):` (design.md 15): AUDIENCE_File, AUDIENCE_Package,
    // AUDIENCE_Library, AUDIENCE_List with its list's number, or 0 (none, a label without one): the members under it have it
    // beside their class.
    struct LabelAudience
    {
      uint8_t audience = 0;
      uint16_t list = 0;
    };
    LabelAudience currentAudience;
    bool inRecovery = false;
    // Every error() as it was called, a recovery's own too (diagnostics keeps the first of each): a
    // C struct's body that had one is one the import could not read in full (the safety net in
    // parseClassOrElaborated).
    std::vector<Diagnostic> allErrors;
    int depth = 0;
    // The depth of the parseType whose type leaves its `*`, `&` and `...` to the expression around it (parseTypeAsExpr's of
    // `decltype(p)::size * 1000`), or -1.
    int bareTypeDepth = -1;
  public:
    bool externC = false; // Inside extern "C".
    Dialect dialect = Dialect::Cpp; // what the file is written in (parser.hpp)
    bool typedefDeclarators = false; // the declarators being parsed are a typedef's (design.md 22)
    bool externDeclarators = false; // the declarators being parsed are an extern declaration's
    const Declarator* parameterDeclarator = nullptr; // the declarator of the parameter being parsed (parseParameter)
    std::vector<ParenExpr*> safeHolders; // the `?->`s of the postfix chains being parsed (parsePostfix)
    // The `u[]`s parsed and not yet written as their statement's switch (parseStatement): the first token of u, the `[`.
    struct EveryAlternative { uint32_t valueStart, open; };
    std::vector<EveryAlternative> everyAlternative;
    uint32_t everyAlternativeCount = 0; // (the names each statement's switch declares: __kpp_union1, __kpp_alternative1, ...)
    const ConfigValues* config = nullptr; // Build configuration, for declaration-scope if constexpr.
    std::vector<uint8_t>* roles = nullptr; // format mode (ParsedFile::formatRoles)
  private:
    std::unordered_set<uint32_t> cTypedefNames; // in C: the typedef names declared so far (what `(Name)` casts to)
    size_t classMembersMark = 0; // where the members of the class being parsed start in scratch
    bool conditionMode = false; // Declarations inside `if (...)` end at ')' instead of ';'.
    bool inRequires = false;    // Inside a requires-clause names are always template-ids.
    uint32_t requiresStart = 0; // (the clause's first token: castsHere)
    // The clause stands before a lambda's parameters, `[]<typename T> requires Small<T> (T x) {...}`: a `(` after a name or a
    // parenthesis at its own level begins them, no call's arguments (C++'s clause takes primary expressions only).
    bool requiresBeforeParameters = false;
    bool nestedTemplateHeader = false; // the template header about to be parsed follows another: TemplateHeader::nested
    std::vector<std::pair<uint32_t, Token>> splits; // '>>' tokens split in place, for undo on backtrack.
    std::vector<NamePart> partScratch; // Reused by parseQualifiedName (which may recurse).
    std::vector<uint32_t> templateTypeNames; // type parameters of the templates being parsed: known type names
    // Their parameters declared `type name`, and the constants of the blocks being parsed (declareLocal): names of no template.
    std::vector<uint32_t> templateValueNames;
    // kpp's own sources: the names the blocks being parsed declare, in order, each a type (a local `using`, typedef, class
    // or enumeration, a type parameter of a lambda or a for constexpr) or not (a variable, a structured binding, a
    // lambda's parameter or init-capture, a handler's parameter, a for constexpr's value): `(SizeType)-1` casts where
    // SizeType is a local type, and `(count) - 1` subtracts where count is a local variable, whatever the program's names
    // are (localNameKind). A block, a statement and (in kpp) a case label drop the names declared in them.
    std::vector<std::pair<uint32_t, bool>> localNames;
    size_t usingNames = 0; // how many using-declarations it has parsed (parseBlockAfter)
    // The value variables of the for constexpr loops being parsed (`for constexpr (auto a :
    // alternatives(U))`): `a.type` names a type (design.md 8.5).
    std::vector<uint32_t> descriptorNames;

    // Expression inside template arguments: no top-level '>' so relational operators are off.
    bool noGreater = false;
  };

  template<> constexpr NodeKind Parser::nodeKindOf<NamedType>() { return NodeKind::NamedType; }
  template<> constexpr NodeKind Parser::nodeKindOf<PointerType>() { return NodeKind::PointerType; }
  template<> constexpr NodeKind Parser::nodeKindOf<LRefType>() { return NodeKind::LRefType; }
  template<> constexpr NodeKind Parser::nodeKindOf<RRefType>() { return NodeKind::RRefType; }
  template<> constexpr NodeKind Parser::nodeKindOf<ConstType>() { return NodeKind::ConstType; }
  template<> constexpr NodeKind Parser::nodeKindOf<ArrayType>() { return NodeKind::ArrayType; }
  template<> constexpr NodeKind Parser::nodeKindOf<FunctionType>() { return NodeKind::FunctionType; }
  template<> constexpr NodeKind Parser::nodeKindOf<DecltypeType>() { return NodeKind::DecltypeType; }
  template<> constexpr NodeKind Parser::nodeKindOf<AutoType>() { return NodeKind::AutoType; }
  template<> constexpr NodeKind Parser::nodeKindOf<BuiltinType>() { return NodeKind::BuiltinType; }
  template<> constexpr NodeKind Parser::nodeKindOf<MemberPointerType>() { return NodeKind::MemberPointerType; }
  template<> constexpr NodeKind Parser::nodeKindOf<PackType>() { return NodeKind::PackType; }
  template<> constexpr NodeKind Parser::nodeKindOf<NamespaceDecl>() { return NodeKind::NamespaceDecl; }
  template<> constexpr NodeKind Parser::nodeKindOf<ClassDecl>() { return NodeKind::ClassDecl; }
  template<> constexpr NodeKind Parser::nodeKindOf<EnumDecl>() { return NodeKind::EnumDecl; }
  template<> constexpr NodeKind Parser::nodeKindOf<EnumeratorDecl>() { return NodeKind::EnumeratorDecl; }
  template<> constexpr NodeKind Parser::nodeKindOf<FunctionDecl>() { return NodeKind::FunctionDecl; }
  template<> constexpr NodeKind Parser::nodeKindOf<ParamDecl>() { return NodeKind::ParamDecl; }
  template<> constexpr NodeKind Parser::nodeKindOf<VariableDecl>() { return NodeKind::VariableDecl; }
  template<> constexpr NodeKind Parser::nodeKindOf<UsingAliasDecl>() { return NodeKind::UsingAliasDecl; }
  template<> constexpr NodeKind Parser::nodeKindOf<UsingDirectiveDecl>() { return NodeKind::UsingDirectiveDecl; }
  template<> constexpr NodeKind Parser::nodeKindOf<UsingNameDecl>() { return NodeKind::UsingNameDecl; }
  template<> constexpr NodeKind Parser::nodeKindOf<TemplateParamDecl>() { return NodeKind::TemplateParamDecl; }
  template<> constexpr NodeKind Parser::nodeKindOf<StaticAssertDecl>() { return NodeKind::StaticAssertDecl; }
  template<> constexpr NodeKind Parser::nodeKindOf<MacroDecl>() { return NodeKind::MacroDecl; }
  template<> constexpr NodeKind Parser::nodeKindOf<ErrorDecl>() { return NodeKind::ErrorDecl; }
  template<> constexpr NodeKind Parser::nodeKindOf<EmptyDecl>() { return NodeKind::EmptyDecl; }
  template<> constexpr NodeKind Parser::nodeKindOf<DeductionGuideDecl>() { return NodeKind::DeductionGuideDecl; }
  template<> constexpr NodeKind Parser::nodeKindOf<ExplicitInstantiationDecl>() { return NodeKind::ExplicitInstantiationDecl; }
  template<> constexpr NodeKind Parser::nodeKindOf<AsmDecl>() { return NodeKind::AsmDecl; }
  template<> constexpr NodeKind Parser::nodeKindOf<FriendDecl>() { return NodeKind::FriendDecl; }
  template<> constexpr NodeKind Parser::nodeKindOf<ImportDecl>() { return NodeKind::ImportDecl; }
  template<> constexpr NodeKind Parser::nodeKindOf<AssertStmt>() { return NodeKind::AssertStmt; }
  template<> constexpr NodeKind Parser::nodeKindOf<CallerExpr>() { return NodeKind::CallerExpr; }
  template<> constexpr NodeKind Parser::nodeKindOf<NameofExpr>() { return NodeKind::NameofExpr; }
  template<> constexpr NodeKind Parser::nodeKindOf<NoexceptExpr>() { return NodeKind::NoexceptExpr; }
  template<> constexpr NodeKind Parser::nodeKindOf<BlockStmt>() { return NodeKind::BlockStmt; }
  template<> constexpr NodeKind Parser::nodeKindOf<ExprStmt>() { return NodeKind::ExprStmt; }
  template<> constexpr NodeKind Parser::nodeKindOf<DeclStmt>() { return NodeKind::DeclStmt; }
  template<> constexpr NodeKind Parser::nodeKindOf<IfStmt>() { return NodeKind::IfStmt; }
  template<> constexpr NodeKind Parser::nodeKindOf<ForStmt>() { return NodeKind::ForStmt; }
  template<> constexpr NodeKind Parser::nodeKindOf<RangeForStmt>() { return NodeKind::RangeForStmt; }
  template<> constexpr NodeKind Parser::nodeKindOf<ForConstexprStmt>() { return NodeKind::ForConstexprStmt; }
  template<> constexpr NodeKind Parser::nodeKindOf<WhileStmt>() { return NodeKind::WhileStmt; }
  template<> constexpr NodeKind Parser::nodeKindOf<DoStmt>() { return NodeKind::DoStmt; }
  template<> constexpr NodeKind Parser::nodeKindOf<SwitchStmt>() { return NodeKind::SwitchStmt; }
  template<> constexpr NodeKind Parser::nodeKindOf<CaseStmt>() { return NodeKind::CaseStmt; }
  template<> constexpr NodeKind Parser::nodeKindOf<DefaultStmt>() { return NodeKind::DefaultStmt; }
  template<> constexpr NodeKind Parser::nodeKindOf<ReturnStmt>() { return NodeKind::ReturnStmt; }
  template<> constexpr NodeKind Parser::nodeKindOf<BreakStmt>() { return NodeKind::BreakStmt; }
  template<> constexpr NodeKind Parser::nodeKindOf<ContinueStmt>() { return NodeKind::ContinueStmt; }
  template<> constexpr NodeKind Parser::nodeKindOf<GotoStmt>() { return NodeKind::GotoStmt; }
  template<> constexpr NodeKind Parser::nodeKindOf<LabelStmt>() { return NodeKind::LabelStmt; }
  template<> constexpr NodeKind Parser::nodeKindOf<TryStmt>() { return NodeKind::TryStmt; }
  template<> constexpr NodeKind Parser::nodeKindOf<EmptyStmt>() { return NodeKind::EmptyStmt; }
  template<> constexpr NodeKind Parser::nodeKindOf<ErrorStmt>() { return NodeKind::ErrorStmt; }
  template<> constexpr NodeKind Parser::nodeKindOf<FallthroughStmt>() { return NodeKind::FallthroughStmt; }
  template<> constexpr NodeKind Parser::nodeKindOf<AsmStmt>() { return NodeKind::AsmStmt; }
  template<> constexpr NodeKind Parser::nodeKindOf<MacroStmt>() { return NodeKind::MacroStmt; }
  template<> constexpr NodeKind Parser::nodeKindOf<NameExpr>() { return NodeKind::NameExpr; }
  template<> constexpr NodeKind Parser::nodeKindOf<LiteralExpr>() { return NodeKind::LiteralExpr; }
  template<> constexpr NodeKind Parser::nodeKindOf<ThisExpr>() { return NodeKind::ThisExpr; }
  template<> constexpr NodeKind Parser::nodeKindOf<HeldExpr>() { return NodeKind::HeldExpr; }
  template<> constexpr NodeKind Parser::nodeKindOf<DefaultValueExpr>() { return NodeKind::DefaultValueExpr; }
  template<> constexpr NodeKind Parser::nodeKindOf<CallExpr>() { return NodeKind::CallExpr; }
  template<> constexpr NodeKind Parser::nodeKindOf<IndexExpr>() { return NodeKind::IndexExpr; }
  template<> constexpr NodeKind Parser::nodeKindOf<MemberExpr>() { return NodeKind::MemberExpr; }
  template<> constexpr NodeKind Parser::nodeKindOf<UnaryExpr>() { return NodeKind::UnaryExpr; }
  template<> constexpr NodeKind Parser::nodeKindOf<BinaryExpr>() { return NodeKind::BinaryExpr; }
  template<> constexpr NodeKind Parser::nodeKindOf<ConditionalExpr>() { return NodeKind::ConditionalExpr; }
  template<> constexpr NodeKind Parser::nodeKindOf<CastExpr>() { return NodeKind::CastExpr; }
  template<> constexpr NodeKind Parser::nodeKindOf<NamedCastExpr>() { return NodeKind::NamedCastExpr; }
  template<> constexpr NodeKind Parser::nodeKindOf<SizeofExpr>() { return NodeKind::SizeofExpr; }
  template<> constexpr NodeKind Parser::nodeKindOf<NewExpr>() { return NodeKind::NewExpr; }
  template<> constexpr NodeKind Parser::nodeKindOf<DeleteExpr>() { return NodeKind::DeleteExpr; }
  template<> constexpr NodeKind Parser::nodeKindOf<LambdaExpr>() { return NodeKind::LambdaExpr; }
  template<> constexpr NodeKind Parser::nodeKindOf<BraceInitExpr>() { return NodeKind::BraceInitExpr; }
  template<> constexpr NodeKind Parser::nodeKindOf<ThrowExpr>() { return NodeKind::ThrowExpr; }
  template<> constexpr NodeKind Parser::nodeKindOf<FunctionalCastExpr>() { return NodeKind::FunctionalCastExpr; }
  template<> constexpr NodeKind Parser::nodeKindOf<TypeidExpr>() { return NodeKind::TypeidExpr; }
  template<> constexpr NodeKind Parser::nodeKindOf<FoldExpr>() { return NodeKind::FoldExpr; }
  template<> constexpr NodeKind Parser::nodeKindOf<RequiresExpr>() { return NodeKind::RequiresExpr; }
  template<> constexpr NodeKind Parser::nodeKindOf<ErrorExpr>() { return NodeKind::ErrorExpr; }
  template<> constexpr NodeKind Parser::nodeKindOf<ParenExpr>() { return NodeKind::ParenExpr; }
}

const char* nodeKindName(NodeKind kind)
{
  switch (kind)
  {
#define X(name) case NodeKind::name: return #name;
    KPP_NODE_KINDS(X)
#undef X
  }
  return "?";
}

namespace
{
  // Removes preprocessor directives from the token stream, keeping one branch of every
  // conditional: the first branch, except for `#if 0` where the else-branch is kept. This is a
  // stand-in for real configuration selection, good enough to parse a C++ code base as a corpus.
  void filterDirectives(std::vector<Token>& tokens, std::string_view text)
  {
    bool any = false;
    for (const Token& t : tokens)
      if (t.getKind() == TokenKind::Directive)
      {
        any = true;
        break;
      }
    if (!any)
      return;
    auto directiveName = [&](const Token& t, bool& isIfZero)
    {
      std::string_view s = text.substr(t.offset, t.length);
      size_t i = s[0] == '%' ? 2 : 1; // (`%:if`)
      while (i < s.size() && (s[i] == ' ' || s[i] == '\t'))
        ++i;
      size_t start = i;
      while (i < s.size() && ((s[i] >= 'a' && s[i] <= 'z') || s[i] == '_'))
        ++i;
      std::string_view name = s.substr(start, i - start);
      isIfZero = false;
      if (name == "if")
      {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t'))
          ++i;
        isIfZero = i < s.size() && s[i] == '0' && (i + 1 == s.size() || !(s[i + 1] >= '0' && s[i + 1] <= '9'));
      }
      return name;
    };
    std::vector<Token> result;
    result.reserve(tokens.size());
    // Skips tokens until the matching #else/#elif/#endif (stopAtElse) or #endif of the current level.
    auto skipBranch = [&](size_t& i, bool stopAtElse) -> std::string_view
    {
      int level = 0;
      for (; i < tokens.size(); ++i)
      {
        const Token& t = tokens[i];
        if (t.getKind() != TokenKind::Directive)
          continue;
        bool zero;
        std::string_view name = directiveName(t, zero);
        if (name == "if" || name == "ifdef" || name == "ifndef")
          ++level;
        else if (name == "endif")
        {
          if (level == 0)
            return name;
          --level;
        }
        else if (level == 0 && stopAtElse && (name == "else" || name == "elif"))
          return name;
      }
      return {};
    };
    for (size_t i = 0; i < tokens.size(); ++i)
    {
      const Token& t = tokens[i];
      if (t.getKind() != TokenKind::Directive)
      {
        result.push_back(t);
        continue;
      }
      bool zero;
      std::string_view name = directiveName(t, zero);
      if (zero)
      {
        // #if 0: skip to the else branch and take it; a following #elif is treated as taken.
        ++i;
        skipBranch(i, true);
      }
      else if (name == "else" || name == "elif")
      {
        // The first branch was taken; skip the rest up to #endif.
        ++i;
        skipBranch(i, false);
      }
    }
    tokens.swap(result);
  }
}

void parseFile(std::vector<Token>& tokens, std::string_view text, SymbolTable& symbols, ParsedFile& out, Dialect dialect,
               const ConfigValues* config)
{
  if (dialect != Dialect::KppSource)
    filterDirectives(tokens, text);
  {
    // Calling conventions and pointer-size modifiers mean nothing here (one convention on x64),
    // and they appear in positions the declarator grammar does not expect, as in
    // `int (__cdecl* f)(void)` in C headers or `BOOL(__stdcall*)(void)` in converted sources.
    auto isNoise = [&](const Token& t)
    {
      if (TokenKind(t.kind) != TokenKind::Identifier)
        return false;
      std::string_view s(text.data() + t.offset, t.length);
      return s == "__cdecl" || s == "__stdcall" || s == "__fastcall" || s == "__vectorcall" || s == "__thiscall" ||
             s == "__clrcall" || s == "__ptr64" || s == "__ptr32" || s == "__sptr" || s == "__uptr" || s == "__w64" ||
             s == "__unaligned";
    };
    tokens.erase(std::remove_if(tokens.begin(), tokens.end(), isNoise), tokens.end());
  }
  if (dialect == Dialect::C)
  {
    // C headers in the GNU dialect (MinGW-w64's, windows-gnu): `__extension__` before a declaration,
    // `__restrict__` (MSVC's `__restrict`), and `__attribute__((...))` where MSVC's put a calling convention, between a declaration's type
    // and its name and inside a declarator (`typedef int (__attribute__((__cdecl__)) *f)(int)`).
    // Both go, except the attributes that say something about a type (vector_size, aligned, packed,
    // mode), which stay where the declaration grammar takes them, and noreturn and returns_twice, which
    // the parser reads before a declaration's name and after its parameters (glibc's `exit (int __status)
    // __attribute__ ((__noreturn__))`, MinGW-w64's `int __attribute__ ((__nothrow__,__returns_twice__))
    // _setjmp(jmp_buf _Buf, void *_Ctx)`; until 2026-12-05 returns_twice went, and a call of such a
    // function was a plain one). So do what says nothing about a declaration's type or layout wherever it
    // stands: C99's `restrict` (`pthread_mutex_t * restrict __mutex`) and clang's nullability
    // qualifiers (FreeBSD's headers: `int (* _Nullable _close)(void *)` in stdio.h's FILE,
    // `const sigset_t * _Nonnull restrict`). C11's `_Noreturn` stays: the parser reads it.
    auto spelled = [&](const Token& t) { return std::string_view(text.data() + t.offset, t.length); };
    auto identifier = [&](const Token& t, std::string_view s) { return TokenKind(t.kind) == TokenKind::Identifier && spelled(t) == s; };
    auto meaningless = [&](const Token& t)
    {
      if (TokenKind(t.kind) != TokenKind::Identifier)
        return false;
      std::string_view s = spelled(t);
      return s == "__extension__" || s == "__restrict__" || s == "restrict" || s == "_Nonnull" || s == "_Nullable" ||
             s == "_Nullable_result" || s == "_Null_unspecified";
    };
    // A transparent union (`typedef union { const struct sockaddr *__restrict __sockaddr__; ... }
    // __CONST_SOCKADDR_ARG __attribute__ ((__transparent_union__))`: glibc's sys/socket.h read as C, its
    // connect, bind, sendto ...) is a parameter type C passes as the member given, with the first member's
    // ABI. Its typedef becomes the typedef of its first member's type, as C++ reads the same header
    // (`# define __CONST_SOCKADDR_ARG const struct sockaddr *__restrict`): a `const sockaddr*` passes as it
    // is. Until 2026-11-13 the union stayed, and nothing converted to it (the game's Linux build, 9 errors).
    {
      auto is = [&](size_t k, std::string_view s) { return k < tokens.size() && spelled(tokens[k]) == s; };
      // The index of the first of `stop` at the depth of `from` (parentheses, brackets and braces), or the end.
      auto findAtDepth = [&](size_t from, std::string_view stop, size_t end)
      {
        int depth = 0;
        for (size_t k = from; k < end; ++k)
        {
          std::string_view s = spelled(tokens[k]);
          if (depth == 0 && s == stop)
            return k;
          if (s == "(" || s == "[" || s == "{")
            ++depth;
          else if (s == ")" || s == "]" || s == "}")
            --depth;
        }
        return end;
      };
      std::vector<Token> rewritten;
      rewritten.reserve(tokens.size());
      for (size_t i = 0; i < tokens.size(); ++i)
      {
        if (is(i, "typedef") && is(i + 1, "union"))
        {
          // (a union with a body: its `{` before the declaration's `;`, which findAtDepth steps over inside braces)
          size_t end = findAtDepth(i + 2, ";", tokens.size());
          size_t open = findAtDepth(i + 2, "{", end);
          size_t close = open < end ? findAtDepth(open + 1, "}", end) : end;
          bool transparent = false;
          for (size_t k = close; k < end; ++k)
            transparent = transparent || is(k, "__transparent_union__") || is(k, "transparent_union");
          for (size_t k = i + 2; k < open && k < end; ++k)
            transparent = transparent || is(k, "__transparent_union__") || is(k, "transparent_union");
          size_t member = transparent ? findAtDepth(open + 1, ";", close) : close;
          // The first member: its type, the tokens before its name (a plain declarator, `T *name`).
          bool plain = member < close && member > open + 2 && TokenKind(tokens[member - 1].kind) == TokenKind::Identifier;
          // The typedef's name: the identifier after the braces that no __attribute__ holds.
          size_t name = tokens.size();
          int names = 0;
          for (size_t k = close + 1; plain && k < end; ++k)
          {
            if (is(k, "__attribute__") && is(k + 1, "("))
            {
              k = findAtDepth(k + 2, ")", end); // (at the attribute's own closing parenthesis)
              continue;
            }
            if (TokenKind(tokens[k].kind) == TokenKind::Identifier)
              name = k, ++names;
          }
          if (plain && names == 1)
          {
            rewritten.push_back(tokens[i]);
            for (size_t k = open + 1; k + 1 < member; ++k)
              rewritten.push_back(tokens[k]);
            rewritten.push_back(tokens[name]);
            rewritten.push_back(tokens[end]);
            i = end;
            continue;
          }
        }
        rewritten.push_back(tokens[i]);
      }
      tokens = std::move(rewritten);
    }
    std::vector<Token> kept;
    kept.reserve(tokens.size());
    for (size_t i = 0; i < tokens.size(); ++i)
    {
      if (meaningless(tokens[i]))
        continue;
      if (identifier(tokens[i], "__attribute__") && i + 2 < tokens.size() && spelled(tokens[i + 1]) == "(" && spelled(tokens[i + 2]) == "(")
      {
        size_t end = i + 1;
        bool typeAttribute = false;
        for (int depth = 0; end < tokens.size(); ++end)
        {
          std::string_view s = spelled(tokens[end]);
          if (s == "(")
            ++depth;
          else if (s == ")" && --depth == 0)
            break;
          else if (TokenKind(tokens[end].kind) == TokenKind::Identifier)
          {
            std::string_view a = s;
            if (a.size() > 4 && a.starts_with("__") && a.ends_with("__"))
              a = a.substr(2, a.size() - 4);
            if (a == "vector_size" || a == "aligned" || a == "align" || a == "packed" || a == "mode")
              typeAttribute = true;
            else if (a == "noreturn") // (kept for the parser, which reads it: the function never returns)
              typeAttribute = true;
            else if (a == "returns_twice") // (and this: a call of the function returns twice, FunctionDecl::returnsTwice)
              typeAttribute = true;
            else if (a == "weak") // (and this: the link may have no definition of it, FunctionDecl::weak)
              typeAttribute = true;
          }
        }
        if (!typeAttribute && end < tokens.size())
        {
          i = end; // past its closing ')'
          continue;
        }
      }
      // GCC's other spellings of signed, volatile and const are those keywords: Linux's asm-generic/int-ll64.h's `typedef
      // __signed__ int __s32;`, drm.h's `__volatile__ unsigned int lock;`. Until 2026-12-01 they were names, and Linux's __s8
      // ... __s64 no types: "the layout of input_event: the member value (`__s32 value`) names '__s32', which is not declared".
      // And C's `_Alignof`, GCC's `__alignof__`, is alignof (`long long x __attribute__((__aligned__(__alignof__(long long))));`,
      // clang's stddef.h).
      if (TokenKind(tokens[i].kind) == TokenKind::Identifier)
      {
        std::string_view s = spelled(tokens[i]);
        bool isSigned = s == "__signed__" || s == "__signed", isVolatile = s == "__volatile__" || s == "__volatile";
        bool isAlignof = s == "_Alignof" || s == "__alignof__" || s == "__alignof";
        if (isSigned || isVolatile || isAlignof || s == "__const__" || s == "__const")
        {
          Token keyword = tokens[i];
          keyword.kind = uint32_t(TokenKind::Keyword);
          keyword.id = uint32_t(isSigned ? Kw::signed_ : isVolatile ? Kw::volatile_ : isAlignof ? Kw::alignof_ : Kw::const_);
          kept.push_back(keyword);
          continue;
        }
      }
      kept.push_back(tokens[i]);
    }
    tokens = std::move(kept);
  }
  if (dialect == Dialect::KppSource)
    dropConfigDeclarations(tokens, text, &out.kppWords); // read before parsing (config.cpp)
  out.tokens = &tokens;
  out.text = text;
  // The game's files take 50 to 62 bytes of AST per token (10th to 75th percentile): sized at the low end, a file that
  // needs more takes a small second chunk, which wastes less than a large first one does in every file.
  out.arena.reserve(tokens.size() * 50 + 4096);
  // kpp has no preprocessor (design.md 7): a directive is an error, at its own line, never a line skipped
  // (`#include` did nothing and the lines between `#ifdef NOPE` and `#endif` compiled, until 2026-11-06).
  // Each moves behind the End token, where no parse reaches it and the message still finds it.
  if (dialect == Dialect::KppSource)
  {
    auto directive = [](const Token& t) { return t.getKind() == TokenKind::Directive; };
    auto first = std::stable_partition(tokens.begin(), tokens.end(), [&](const Token& t) { return !directive(t); });
    for (size_t i = size_t(first - tokens.begin()); i < tokens.size(); ++i)
      out.diagnostics.push_back({uint32_t(i), "kpp has no preprocessor (design.md 7): an import, a `when` or `if constexpr` says what this line would"});
  }
  Parser parser(tokens, text, symbols, out);
  parser.externC = dialect == Dialect::C;
  parser.dialect = dialect;
  if (dialect != Dialect::KppSource) // (C++ the converter reads and C headers keep C++'s pointer, design.md 23d)
    out.thisReference = false;
  parser.config = config;
  parser.roles = out.formatRoles;
  parser.parseTranslationUnit();
  if (out.thisReference)
    markRequiredThis(out.decls); // (design.md 23c)
  else if (dialect == Dialect::KppSource)
    markLaterMembers(out.decls);
}
