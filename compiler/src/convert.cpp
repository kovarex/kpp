#include "convert.hpp"
#include "parser.hpp"
#include "Ast/AstWalk.hpp"
#include "source.hpp"
#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <numeric>
#include <optional>
#include <set>
#include <sstream>
#include <unordered_map>
#include <unordered_set>
#include <utility>

// The member functions whose bodies go inside their classes: collectInlineBodies.
struct InlineBodies
{
  std::unordered_map<const Decl*, uint32_t> declarations, definitions;
  std::map<std::string, size_t> kept; // why a definition stays outside, counted
  // The definitions whose declaration elsewhere says [[noreturn]] and they do not (collectNoreturn):
  // the declaration goes (a namespace's, which the definition stands for), so the definition says it.
  std::unordered_set<const Decl*> noreturn;
  // And those whose declaration elsewhere has GCC's constructor or destructor attribute and they do not: the attribute,
  // for the definition (collectStartup).
  std::unordered_map<const Decl*, std::string> startup;
  // The functions and variables that a `#pragma weak NAME` makes weak, or whose definition does not say it where another
  // declaration has GCC's weak attribute (collectWeak): each is written with the attribute.
  std::unordered_set<const Decl*> weak;
};

// The default arguments that a function's definition gives and its declaration in another file does not (collectDefinitionDefaults).
struct DefinitionDefaults
{
  // Those of the member functions, by the class's declaration, where they are written: the parameter's index and the
  // default's text; and the definitions' parameters that they are taken from.
  std::map<const Decl*, std::vector<std::pair<size_t, std::string>>> declarations;
  std::set<const Decl*> taken;
  // Those that let out arguments of a call which C++ gives to another function: the definition, the parameter's index
  // and the other declaration of its name.
  struct Clash
  {
    const FunctionDecl* definition = nullptr;
    size_t parameter = 0;
    const Decl* other = nullptr;
  };
  std::vector<Clash> clashes;
};

// A class's own `using super = X;` (kpp's super is built in, the first base, and nothing declares it:
// design.md 23f), by the class: whether X is the first base, and X as written and its last name.
// collectSuperAliases.
struct SuperAlias
{
  bool firstBase = false;
  std::string written, last;
};
using SuperAliases = std::unordered_map<const Decl*, SuperAlias>;

namespace
{
  struct Edit
  {
    uint32_t offset;
    uint32_t length; // 0: an insertion
    std::string text;
    bool before = false; // an insertion that goes before a replacement at its offset (FileConverter::insertBefore)
    // FileConverter::insertFirst's: the length of the token at its offset, whose own rewrite it goes before; an edit there
    // that rewrites more than that token (a removal of the declaration) drops it (firstDropped)
    uint32_t firstOf = 0;
    bool closes = false; // an insertion that ends what stands before its offset (FileConverter::insertClosing)
  };

  // Whether the insertion sorted[i] (insertFirst's) goes with an edit at its offset that rewrites more than its token.
  bool firstDropped(const std::vector<Edit>& sorted, size_t i)
  {
    if (sorted[i].firstOf == 0)
      return false;
    for (size_t k = i + 1; k < sorted.size() && sorted[k].offset == sorted[i].offset; ++k)
      if (sorted[k].length > sorted[i].firstOf)
        return true;
    return false;
  }

  struct Counts
  {
    void add(const std::string& what, int n = 1) { values[what] += n; }

    std::map<std::string, int> values;
  };

  // The scoped library whose interface header `path` names, an input's path or an #include's as it is written: `headers`
  // has each as the library's users include it (scopedNamesOf), which is the whole path or its end.
  const std::string* scopedLibraryOfHeader(const std::map<std::string, std::string>& headers, const std::string& path)
  {
    for (size_t at = 0;; ++at)
    {
      if (auto header = headers.find(path.substr(at)); header != headers.end())
        return &header->second;
      at = path.find('/', at);
      if (at == std::string::npos)
        return nullptr;
    }
  }

  // A C integer constant that the conversion reads (cEnumeratorValues, cArrayDesignators): an integer literal (with u or
  // l after it), signed or parenthesized, or an enumerator whose value is known, by its name (C's enumerators are the
  // file's names, and the resolver does not see an array designator's index). Anything else has no value here.
  std::optional<int64_t> cIntegerConstant(Expr* e, const std::vector<Token>& tokens, std::string_view text,
                                          const std::map<std::string, int64_t>& enumerators)
  {
    if (!e)
      return std::nullopt;
    switch (e->kind)
    {
      case NodeKind::ParenExpr:
        return cIntegerConstant(static_cast<ParenExpr*>(e)->inner, tokens, text, enumerators);
      case NodeKind::UnaryExpr:
      {
        auto* u = static_cast<UnaryExpr*>(e);
        if (u->isKeyword || u->postfix || (P(u->op) != P::Minus && P(u->op) != P::Plus))
          return std::nullopt;
        std::optional<int64_t> value = cIntegerConstant(u->operand, tokens, text, enumerators);
        return value && P(u->op) == P::Minus ? std::optional<int64_t>(-*value) : value;
      }
      case NodeKind::LiteralExpr:
      {
        if (static_cast<LiteralExpr*>(e)->literalKind != TokenKind::Number || e->token >= tokens.size())
          return std::nullopt;
        std::string spelled(text.substr(tokens[e->token].offset, tokens[e->token].length));
        char* end = nullptr;
        errno = 0;
        long long value = std::strtoll(spelled.c_str(), &end, 0);
        if (errno || end == spelled.c_str() || std::string_view(end).find_first_not_of("uUlL") != std::string_view::npos)
          return std::nullopt;
        return int64_t(value);
      }
      case NodeKind::NameExpr:
        if (e->token >= tokens.size() || tokens[e->token].getKind() != TokenKind::Identifier)
          return std::nullopt;
        if (auto it = enumerators.find(std::string(text.substr(tokens[e->token].offset, tokens[e->token].length)));
            it != enumerators.end())
          return it->second;
        return std::nullopt;
      default:
        return std::nullopt;
    }
  }

#include "Converter/PreprocessorConfiguration.inl"
#include "Converter/IfEval.inl"
#include "Converter/Preprocessor.inl"
#include "Converter/NameMap.inl"
#include "Converter/Variants.inl"
#include "Converter/Overrides.inl"
#include "Converter/MacroKinds.inl"
#include "Converter/ParamNamePlace.inl"
#include "Converter/TemplateHead.inl"
#include "Converter/NativeTests.inl"
#include "Converter/CatchTests.inl"
#include "Converter/GoogleTests.inl"
#include "Converter/AlignContinuations.inl"
#include "Converter/FileConverter.hpp"

  // The conversion's roots and the names their files are keyed below (relativeTo: a file's key, by which its overrides
  // are found and below which it is written): a root's directory's name (a file given alone: the directory it is in),
  // and for a file given alone the names of the directories above it, as far as they tell it from another root's
  // directory of that name. SDL3's config names the files of its Linux build, in src/audio/dummy/ and src/video/dummy/,
  // src/gpu/vulkan/ and src/render/vulkan/, ...: keyed `dummy/...` and `vulkan/...`, the files of each name's directories
  // were written into one of them, and a file of one name in two of them would have been one file. Two directories
  // given of one name keep it, and are an error where their files' keys cannot tell them apart (convertToKpp): a
  // directory above or below one of them can be given instead, where a file given alone has no other. A root inside
  // a directory given before it names nothing: its files are keyed below that directory (re2's re2/bitstate.cc, after
  // libraries/re2).
  struct ConvertRoots
  {
    std::vector<std::filesystem::path> paths;       // absolute and normal
    std::vector<std::filesystem::path> directories; // paths[i]'s directory (a file given alone: the one it is in)
    std::vector<std::string> names;                 // the start of the keys of paths[i]'s files: `dummy`, `audio/dummy`
    std::vector<bool> naming;                       // paths[i] is inside no directory given before it
  };

  ConvertRoots convertRoots(const std::vector<std::filesystem::path>& given)
  {
    ConvertRoots roots;
    std::error_code ec;
    std::vector<std::vector<std::string>> above; // (directories[i]'s names, its own first)
    for (const auto& root : given)
    {
      std::filesystem::path r = std::filesystem::absolute(root, ec).lexically_normal();
      bool directory = std::filesystem::is_directory(r, ec);
      bool naming = true;
      for (size_t k = 0; k < roots.paths.size(); ++k)
        if (std::filesystem::path inside = r.lexically_relative(roots.paths[k]);
            roots.directories[k] == roots.paths[k] && !inside.empty() && inside.native()[0] != '.')
          naming = false;
      roots.paths.push_back(r);
      roots.directories.push_back(directory ? r : r.parent_path());
      roots.naming.push_back(naming);
      // (`src\`, which lexically_normal leaves with an empty name: its files keyed by their path below it, as before)
      roots.names.push_back(roots.directories.back().filename().generic_string());
      std::vector<std::string> names;
      for (const auto& name : roots.directories.back().relative_path())
        if (!name.empty())
          names.insert(names.begin(), name.generic_string());
      above.push_back(names);
    }
    std::vector<size_t> depth(roots.paths.size(), 1);
    for (bool longer = true; longer;)
    {
      longer = false;
      std::map<std::string, std::vector<size_t>> byName;
      for (size_t i = 0; i < roots.paths.size(); ++i)
        if (roots.naming[i] && !roots.names[i].empty())
          byName[roots.names[i]].push_back(i);
      for (const auto& [name, named] : byName)
        if (std::any_of(named.begin(), named.end(),
                        [&](size_t i) { return roots.directories[i] != roots.directories[named[0]]; }))
          for (size_t i : named)
            if (roots.directories[i] != roots.paths[i] && depth[i] < above[i].size())
            {
              roots.names[i] = above[i][depth[i]++] + "/" + roots.names[i];
              longer = true;
            }
    }
    return roots;
  }

  std::string relativeTo(const std::filesystem::path& p, const ConvertRoots& roots)
  {
    std::error_code ec;
    std::filesystem::path abs = std::filesystem::absolute(p, ec).lexically_normal();
    for (size_t i = 0; i < roots.paths.size(); ++i)
    {
      const std::filesystem::path& r = roots.paths[i];
      if (abs == r && r.has_parent_path())
        return (std::filesystem::path(roots.names[i]) / r.filename()).generic_string(); // a file given alone keeps its directory
      std::filesystem::path rel = abs.lexically_relative(r);
      if (!rel.empty() && rel.native()[0] != '.')
        return (std::filesystem::path(roots.names[i]) / rel).generic_string();
    }
    return abs.filename().generic_string();
  }
}

// C++'s keywords that C does not have, and kpp's `when` (design.md 19). C's own (and those it has as macros of its
// headers: bool, true, false, alignas, static_assert, thread_local, wchar_t) stay keywords.
static bool cppOnlyKeyword(Kw keyword)
{
  static const Kw cppOnly[] = {Kw::and_, Kw::and_eq_, Kw::bitand_, Kw::bitor_, Kw::catch_, Kw::char8_t_, Kw::class_, Kw::compl_,
                               Kw::concept_, Kw::consteval_, Kw::constexpr_, Kw::constinit_, Kw::const_cast_, Kw::co_await_,
                               Kw::co_return_, Kw::co_yield_, Kw::decltype_, Kw::delete_, Kw::dynamic_cast_, Kw::explicit_,
                               Kw::export_, Kw::friend_, Kw::mutable_, Kw::namespace_, Kw::new_, Kw::noexcept_, Kw::not_,
                               Kw::not_eq_, Kw::operator_, Kw::or_, Kw::or_eq_, Kw::private_, Kw::protected_, Kw::public_,
                               Kw::reinterpret_cast_, Kw::requires_, Kw::static_cast_, Kw::template_, Kw::this_, Kw::throw_,
                               Kw::try_, Kw::typeid_, Kw::typename_, Kw::using_, Kw::virtual_, Kw::xor_, Kw::xor_eq_,
                               Kw::when_};
  return std::find(std::begin(cppOnly), std::end(cppOnly), keyword) != std::end(cppOnly);
}

void cImportKeywordsAsNames(std::vector<Token>& tokens, std::string_view text, SymbolTable& symbols)
{
  for (Token& t : tokens)
    if (t.getKind() == TokenKind::Keyword && cppOnlyKeyword(Kw(t.id)))
    {
      t.kind = uint32_t(TokenKind::Identifier);
      t.id = symbols.intern(std::string(text.substr(t.offset, t.length)) + "_");
    }
}

void cKeywordsAsNames(std::vector<Token>& tokens, std::string_view text, SymbolTable& symbols,
                      const std::map<std::string, std::string>* keywordMacros)
{
  for (Token& t : tokens)
    if (t.getKind() == TokenKind::Keyword && cppOnlyKeyword(Kw(t.id)))
    {
      t.kind = uint32_t(TokenKind::Identifier);
      t.id = symbols.intern(text.substr(t.offset, t.length));
    }
    else if (t.getKind() == TokenKind::Identifier && keywordMacros && !keywordMacros->empty())
      if (auto macro = keywordMacros->find(std::string(text.substr(t.offset, t.length))); macro != keywordMacros->end())
      {
        t.kind = uint32_t(TokenKind::Keyword);
        t.id = lookupKeyword(macro->second);
      }
}

void cppKeywordsAsNames(std::vector<Token>& tokens, std::string_view text, SymbolTable& symbols)
{
  for (Token& t : tokens)
    if (t.is(Kw::when_))
    {
      t.kind = uint32_t(TokenKind::Identifier);
      t.id = symbols.intern(text.substr(t.offset, t.length));
    }
}

void cLiteralSuffixesAsNames(std::vector<Token>& tokens, std::string_view text, SymbolTable& symbols)
{
  // (the literal's end: its closing quote, and the name after it, if any)
  auto suffixAt = [&](const Token& t) -> uint32_t
  {
    if ((t.getKind() != TokenKind::String && t.getKind() != TokenKind::Char) || t.length < 2)
      return 0;
    uint32_t end = t.offset + t.length, k = end;
    while (k > t.offset && isIdentChar(text[k - 1]))
      --k;
    return k < end && k > t.offset + 1 && (text[k - 1] == '"' || text[k - 1] == '\'') ? k : 0;
  };
  size_t count = 0;
  for (const Token& t : tokens)
    count += suffixAt(t) != 0;
  if (count == 0)
    return;
  std::vector<Token> out;
  out.reserve(tokens.size() + count);
  for (const Token& t : tokens)
  {
    uint32_t at = suffixAt(t);
    if (!at)
    {
      out.push_back(t);
      continue;
    }
    Token literal = t, name = t;
    literal.length = at - t.offset;
    name.offset = at;
    name.length = t.offset + t.length - at;
    name.spliced = 0;
    std::string_view spelled = text.substr(name.offset, name.length);
    uint32_t keyword = lookupKeyword(spelled);
    name.kind = uint32_t(keyword != UINT32_MAX ? TokenKind::Keyword : TokenKind::Identifier);
    name.id = keyword != UINT32_MAX ? keyword : symbols.intern(spelled);
    out.push_back(literal);
    out.push_back(name);
  }
  tokens = std::move(out);
}

void cStatementMacroEnds(std::vector<Token>& tokens, std::string_view text, const std::set<std::string>& statementMacros,
                         const std::set<std::string>& functionStatementMacros)
{
  if (statementMacros.empty() && functionStatementMacros.empty())
    return;
  std::vector<Token> out;
  out.reserve(tokens.size());
  // (each open brace: whether it opens code, a function's body or a block in one, not a struct's members or an initializer)
  std::vector<bool> braces;
  auto last = [&]() -> std::optional<Token> // the token before, past directives (a copy: the `;`s written grow `out`)
  {
    for (size_t k = out.size(); k-- > 0;)
      if (out[k].getKind() != TokenKind::Directive)
        return out[k];
    return std::nullopt;
  };
  auto statementBefore = [](const Token& before) // a statement starts after it, in code (`:` ends a case's or a label)
  {
    return before.is(P::LBrace) || before.is(P::RBrace) || before.is(P::Semi) || before.is(P::Colon) ||
           before.is(Kw::else_) || before.is(Kw::do_);
  };
  auto endAfter = [&](const Token& t) // a `;` of no length after t
  {
    Token end = t;
    end.offset = t.offset + t.length;
    end.length = 0;
    end.kind = uint32_t(TokenKind::Punctuator);
    end.spliced = 0;
    end.id = uint32_t(P::Semi);
    out.push_back(end);
  };
  // (a name in capitals, as the parse's macro names are: two characters or more, a letter among them and no small one)
  auto capitals = [](std::string_view name)
  {
    bool letter = false;
    for (char c : name)
      if (c >= 'a' && c <= 'z')
        return false;
      else
        letter = letter || (c >= 'A' && c <= 'Z');
    return letter && name.size() >= 2;
  };
  size_t useEnd = SIZE_MAX; // the `)` of a function-like one's use at file scope, which a `;` follows
  for (size_t i = 0; i < tokens.size(); ++i)
  {
    const Token& t = tokens[i];
    std::optional<Token> before = last();
    bool code = !braces.empty() && braces.back();
    if (t.is(P::LBrace))
      braces.push_back(before && (before->is(P::RParen) || (code && statementBefore(*before))));
    else if (t.is(P::RBrace) && !braces.empty())
      braces.pop_back();
    out.push_back(t);
    if (i == useEnd)
    {
      endAfter(t);
      continue;
    }
    if (t.getKind() != TokenKind::Identifier || !(code || braces.empty()))
      continue;
    std::string name(text.substr(t.offset, t.length));
    if (braces.empty() && i + 1 < tokens.size() && tokens[i + 1].is(P::LParen) && capitals(name) &&
        functionStatementMacros.count(name) && (!before || before->is(P::Semi) || before->is(P::RBrace) || before->is(P::RParen)))
    {
      size_t close = i + 1;
      for (int depth = 0; close < tokens.size(); ++close)
        if (tokens[close].is(P::LParen))
          ++depth;
        else if (tokens[close].is(P::RParen) && --depth == 0)
          break;
      size_t next = close + 1;
      while (next < tokens.size() && tokens[next].getKind() == TokenKind::Directive)
        ++next;
      if (next < tokens.size() &&
          (tokens[next].getKind() == TokenKind::Identifier || tokens[next].getKind() == TokenKind::Keyword))
        useEnd = close;
      continue;
    }
    if (!code || !statementMacros.count(name))
      continue;
    size_t next = i + 1;
    while (next < tokens.size() && tokens[next].getKind() == TokenKind::Directive)
      ++next;
    if (next < tokens.size() && (tokens[next].is(P::Semi) || tokens[next].is(P::LParen)))
      continue;
    if (!before || !(before->is(P::RParen) || statementBefore(*before)))
      continue;
    endAfter(t);
  }
  tokens = std::move(out);
}

#include "Converter/CMacros.inl"
#include "Converter/SourceConfiguration.inl"
#include "Converter/NamespaceBlocks.inl"
#include "Converter/OwnMacros.inl"
#include "Converter/GivenMacros.inl"
#include "Converter/HeaderMacros.inl"
#include "Converter/MacroArguments.inl"
#include "Converter/ProgramPasses.inl"
#include "Converter/TranslationUnitNames.inl"
#include "Converter/StyleEmptyLines.inl"
#include "Converter/MacroExpansion.inl"
#include "Converter/InterfaceMacros.inl"
#include "Converter/ConvertToKpp.inl"
#include "Converter/ConfigurationMerge.inl"
#include "Converter/SourceEdits.inl"
