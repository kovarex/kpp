// The driver: a compile server's incremental builds: bodies and functions grafted into the kept
// build (steps 3b and 4); its declarations in BodyGraft.hpp (Driver.hpp). A translation unit of its
// own since 2026-11-05 (main.cpp split, stage 2), moved without a change.
#include "Driver.hpp"
#include "LineStarts.hpp"
#include <deque>

namespace driver
{
bool sameToken(const Token& a, std::string_view ta, const Token& b, std::string_view tb)
{
  if (a.kind != b.kind)
    return false;
  switch (a.getKind())
  {
    case TokenKind::Identifier: case TokenKind::Keyword: case TokenKind::Punctuator: case TokenKind::End:
      return a.id == b.id;
    default:
      return ta.substr(a.offset, a.length) == tb.substr(b.offset, b.length);
  }
}

// A false `when`'s dropped declarations (and the declaration-scope `if constexpr` branches the parser
// skipped) are the same in both versions: the same token ranges' tokens, in order. The names a false
// `when` keeps for a lookup to stop at (ParsedFile::absentDecls, ClassDecl::absentMembers) then stay
// the kept file's, their tokens remapped with the rest (remapKeptFile).
bool sameDropped(const ParsedFile& a, const std::vector<Token>& ta, std::string_view xa, const ParsedFile& b, const std::vector<Token>& tb,
                 std::string_view xb)
{
  if (a.droppedTokens.size() != b.droppedTokens.size() || a.droppedWhen != b.droppedWhen)
    return false;
  for (size_t i = 0; i < a.droppedTokens.size(); ++i)
  {
    auto [as, ae] = a.droppedTokens[i];
    auto [bs, be] = b.droppedTokens[i];
    if (ae - as != be - bs || ae > ta.size() || be > tb.size())
      return false;
    for (uint32_t k = 0; k < ae - as; ++k)
      if (!sameToken(ta[as + k], xa, tb[bs + k], xb))
        return false;
  }
  return true;
}

// The nodes of a variable's initializer: of `T x(args)` (the parser's cast that shares the declaration's type: parseInitializer)
// the cast and its arguments, not the type, which is the declaration's.
void forEachInitializerNode(VariableDecl* v, const std::function<void(Node*)>& each)
{
  if (v->init && v->init->kind == NodeKind::FunctionalCastExpr && static_cast<FunctionalCastExpr*>(v->init)->type == v->type)
  {
    each(v->init);
    for (Expr* a : static_cast<FunctionalCastExpr*>(v->init)->args)
      forEachNode(a, each);
    return;
  }
  forEachNode(v->init, each);
}

// Where the initializer of a namespace's or a class's static variable, or that of a static data member's definition outside its
// class (`const i32 Gui::LIMIT = 21;`, until 2026-12-23 not: an edit of one was a build from scratch, spec
// kpp/server_static_member_defined_outside_its_class_gets_another_value), starts in its file's tokens, for collectBodies to pair
// it as a body (from there to the `;`): after its `=`, or its `{` or `(`. UINT32_MAX for none to pair: a declaration of several
// variables (their declarations share its first token: prevSameStart), a structured binding, a variable the compiler generates.
uint32_t initializerStart(const VariableDecl* v, const std::vector<Token>& tokens, bool prevSameStart)
{
  if (!v->init || prevSameStart || v->builtin || v->tupleBinding || v->name.empty() || !v->structuredBindings.empty() ||
      v->endToken >= tokens.size() || !tokens[v->endToken].is(P::Semi))
    return UINT32_MAX;
  if (v->bracedInit || (v->init->kind == NodeKind::FunctionalCastExpr && static_cast<const FunctionalCastExpr*>(v->init)->type == v->type))
  {
    uint32_t open = v->init->token;
    return open > v->token && open < v->endToken && tokens[open].is(v->bracedInit ? P::LBrace : P::LParen) ? open : UINT32_MAX;
  }
  int depth = 0;
  for (uint32_t k = v->token; k < v->endToken; ++k)
    if (tokens[k].is(P::LParen) || tokens[k].is(P::LBracket) || tokens[k].is(P::LBrace))
      ++depth;
    else if (tokens[k].is(P::RParen) || tokens[k].is(P::RBracket) || tokens[k].is(P::RBrace))
      --depth;
    else if (depth == 0 && tokens[k].is(P::Assign))
      return k + 1 < v->endToken ? k + 1 : UINT32_MAX;
  return UINT32_MAX;
}

// Whether a node declares something of its file, numbered in it: a declaration, a lambda.
static bool declaresInFile(const Node* n)
{
  return (n->kind > NodeKind::PackType && n->kind <= NodeKind::ImportDecl) || n->kind == NodeKind::LambdaExpr;
}

// Whether an edit of a variable's initializer (from open) is followed (BodyGraft: the constant's readers found, step 4):
// not when its type is deduced from the initializer (`auto`, `decltype`, an array of no bound), it is a template's (its
// instances copy it) or one instance's member's (`template<> const i32 Box<i32>::LIMIT = 3;`), a thread_local's (built for each
// thread), or the initializer declares something (a lambda's closure, a requires-expression's parameters: declarations of the file,
// numbered in it).
bool initializerEligible(VariableDecl* v, uint32_t open, const std::vector<Token>& tokens, bool templated)
{
  if (templated || (v->flags & (DF_ThreadLocal | DF_Typedef | DF_Specialization)) || v->bitfield)
    return false;
  for (uint32_t k = v->token; k < open; ++k)
    if (tokens[k].is(Kw::auto_) || tokens[k].is(Kw::decltype_) || (tokens[k].is(P::LBracket) && k + 1 < open && tokens[k + 1].is(P::RBracket)))
      return false;
  bool declares = false;
  forEachInitializerNode(v, [&](Node* n) { declares = declares || declaresInFile(n); });
  return !declares;
}

// Where a function's definition starts in its file's tokens, for collectBodies to pair it from there to its `}`: its body's `{`,
// or the `:` of a constructor's member initializers, a part of its body ([dcl.fct.def.general] 1): an edit of them, of the
// arguments of one or of which there are, is an edit of the body. (The last `:` outside brackets before the `{`: a
// conditional's among the arguments of a template, `: Base<x ? 1 : 2>()`, leaves what stands before it to be compared with the
// rest of the file.) Until 2026-12-22 the initializers were compared with the rest of the file, and an edit of one was a change
// outside the bodies, a build from scratch.
uint32_t definitionStart(const FunctionDecl* f, const std::vector<Token>& tokens)
{
  const uint32_t open = f->body->token;
  int depth = 0;
  for (uint32_t k = f->ctorInits.empty() ? 0 : open; k > f->token; --k)
    if (const Token& t = tokens[k - 1]; t.is(P::RParen) || t.is(P::RBracket) || t.is(P::RBrace))
      ++depth;
    else if (t.is(P::LParen) || t.is(P::LBracket) || t.is(P::LBrace))
      --depth;
    else if (depth == 0 && t.is(P::Colon))
      return k - 1;
  return open;
}

// A function's body to pair with its other version's, in b; false: it has none (unclosed: one whose `}` is not there).
static bool bodyOf(FunctionDecl* f, const std::vector<Token>& tokens, bool templated, Body& b, bool& unclosed)
{
  unclosed = false;
  if (!f->body)
    return false;
  uint32_t open = f->body->token;
  // (A body that does not start with `{`, a `union enum`'s generated tag() or a function-try-block, is not a body to pair: its
  // tokens are compared with the rest, and an edit of it is an edit outside the bodies. Until 2026-11-10 it made the whole file
  // not incremental: 261 of the game's 3,929 files have a union enum.)
  if (open >= tokens.size() || !tokens[open].is(P::LBrace))
    return false;
  uint32_t close = open;
  for (int depth = 0; close < tokens.size(); ++close)
    if (tokens[close].is(P::LBrace))
      ++depth;
    else if (tokens[close].is(P::RBrace) && --depth == 0)
      break;
  if (close >= tokens.size())
    return unclosed = true, false;
  open = definitionStart(f, tokens);
  bool eligible = true;
  for (uint32_t k = f->token; eligible && k < open; ++k)
    if (tokens[k].is(Kw::auto_) || tokens[k].is(Kw::decltype_))
      eligible = false; // a deduced return type: callers elsewhere are typed by the body
  b = Body{f, open, close, eligible, templated, bool(f->flags & (DF_Constexpr | DF_Consteval))};
  return true;
}

bool collectBodies(Span<Decl*> decls, const std::vector<Token>& tokens, bool inTemplate, std::vector<Body>& out)
{
  const Decl* prev = nullptr;
  for (Decl* d : decls)
  {
    if (!d)
      continue;
    bool prevSameStart = prev && prev->token == d->token;
    prev = d;
    bool templated = inTemplate || d->isTemplate || !d->templateParams.empty();
    switch (d->kind)
    {
      case NodeKind::NamespaceDecl:
        if (!collectBodies(static_cast<NamespaceDecl*>(d)->decls, tokens, inTemplate, out))
          return false;
        break;
      case NodeKind::ClassDecl:
        if (!collectBodies(static_cast<ClassDecl*>(d)->members, tokens, templated, out))
          return false;
        break;
      case NodeKind::EnumDecl:
        if (!collectBodies(static_cast<EnumDecl*>(d)->members, tokens, templated, out))
          return false;
        break;
      case NodeKind::FunctionDecl:
      {
        Body b;
        bool unclosed = false;
        if (bodyOf(static_cast<FunctionDecl*>(d), tokens, templated, b, unclosed))
          out.push_back(b);
        else if (unclosed)
          return false;
        break;
      }
      case NodeKind::VariableDecl:
      {
        // A namespace's variable or a class's static one (a data member's initializer is its class's layout's default, compared
        // with the rest of the file).
        auto* v = static_cast<VariableDecl*>(d);
        bool container = !v->parent || v->parent->kind == NodeKind::NamespaceDecl ||
                         (v->parent->kind == NodeKind::ClassDecl && (v->flags & DF_Static));
        uint32_t open = container ? initializerStart(v, tokens, prevSameStart) : UINT32_MAX;
        if (open == UINT32_MAX)
          break;
        uint32_t close = v->endToken - 1;
        Body b{nullptr, open, close, initializerEligible(v, open, tokens, templated), templated, false};
        b.v = v;
        out.push_back(b);
        break;
      }
      default:
        break;
    }
  }
  return true;
}

bool errorsInBodies(const ParsedFile& parsed, const std::vector<Body>& bodies)
{
  for (const Diagnostic& d : parsed.diagnostics)
  {
    auto after = std::upper_bound(bodies.begin(), bodies.end(), d.token, [](uint32_t t, const Body& b) { return t < b.open; });
    if (after == bodies.begin())
      return false;
    const Body& b = *std::prev(after);
    if (!b.f || d.token < b.f->body->token || d.token > b.close || b.f->endToken != b.close + 1)
      return false; // (one in a variable's initializer: it may be no variable of the new text; one in a constructor's: the
                    // parser goes on after it where it can, which may be in what follows)
  }
  return true;
}

// Whether the lists of functions and classes that audiences are in a file's two versions (ParsedFile::audienceLists, design.md
// 15) are the same, in order: its declarations, those kept and those the new parse adds, name them by their numbers. One on a
// label of a class in a function's body goes with that body, which only a build from scratch follows.
bool sameAudienceLists(const ParsedFile& old, const ParsedFile& now)
{
  auto inBody = [](const ParsedFile::AudienceList& list)
  {
    for (const Decl* d = list.in; d; d = d->parent)
      if (d->kind == NodeKind::FunctionDecl)
        return true;
    return false;
  };
  auto same = [&](const ParsedFile::AudienceList& a, const ParsedFile::AudienceList& b)
  {
    return a.written() == b.written() && !inBody(a) && !inBody(b);
  };
  return std::equal(old.audienceLists.begin(), old.audienceLists.end(), now.audienceLists.begin(), now.audienceLists.end(), same);
}

const char* const listsChanged = "the lists of functions and classes that audiences are changed (private(Inserter::update, Belt), design.md 15)";
const char* const conditionsChanged = "a condition around declarations is added or removed (a when or an if constexpr, design.md 19)";

bool bodiesOnly(Build& kept, size_t i, std::string text, ChangedFile& out, std::string& why)
{
  const ParsedFile& old = *kept.parsed[i];
  const std::vector<Token>& oldTokens = kept.lexed[i].tokens;
  std::string_view oldText = kept.files[i].text;
  if (kept.files[i].path.extension() != ".kpp" || kept.lexed[i].errorCount)
    return why = "not a .kpp file, or lexical errors", false;
  out.index = i;
  out.text = std::move(text);
  out.lexed = lex(out.text, *kept.symbols);
  out.tokens = out.lexed.tokens;
  out.parsed = std::make_unique<ParsedFile>();
  out.parsed->path = old.path;
  out.parsed->index = old.index;
  out.parsed->lambdaTag = old.lambdaTag;
  out.parsed->package = old.package;
  out.parsed->packageRoot = old.packageRoot;
  out.parsed->audience = old.audience;
  out.parsed->isLibrary = old.isLibrary;
  out.parsed->thisReference = old.thisReference;
  out.parsed->library = old.library;
  out.parsed->libraryScope = old.libraryScope;
  parseFile(out.tokens, out.text, *kept.symbols, *out.parsed, dialectOfPath(out.parsed->path), &kept.options.configValues);
  if (out.lexed.errorCount)
    return why = "the new text has lexical errors", false;
  if (!sameAudienceLists(old, *out.parsed))
    return why = listsChanged, false;
  if (old.declarationConditions.size() != out.parsed->declarationConditions.size())
    return why = conditionsChanged, false;
  if ((old.droppedWhen || out.parsed->droppedWhen) && !sameDropped(old, oldTokens, oldText, *out.parsed, out.tokens, out.text))
    return why = "a false when's dropped declarations changed (their names are kept in the index)", false;
  if (!collectBodies(old.decls, oldTokens, false, out.oldBodies))
    return why = "the function bodies cannot be paired", false;
  if (!collectBodies(out.parsed->decls, out.tokens, false, out.newBodies) || out.oldBodies.size() != out.newBodies.size())
    return why = "the function bodies cannot be paired", false;
  auto byOpen = [](const Body& a, const Body& b) { return a.open < b.open; };
  std::sort(out.oldBodies.begin(), out.oldBodies.end(), byOpen);
  std::sort(out.newBodies.begin(), out.newBodies.end(), byOpen);
  if (!errorsInBodies(old, out.oldBodies))
    return why = "parse errors outside function bodies", false;
  if (!errorsInBodies(*out.parsed, out.newBodies))
    return why = "the new text has parse errors outside function bodies", false;
  // Outside the bodies the token streams must be the same; a body that differs is a change.
  size_t a = 0, b = 0;
  for (size_t k = 0; k <= out.oldBodies.size(); ++k)
  {
    size_t aEnd = k < out.oldBodies.size() ? out.oldBodies[k].open : oldTokens.size();
    size_t bEnd = k < out.newBodies.size() ? out.newBodies[k].open : out.tokens.size();
    if (aEnd < a || bEnd < b || aEnd - a != bEnd - b)
      return why = "a change outside function bodies", false;
    for (; a < aEnd; ++a, ++b)
      if (!sameToken(oldTokens[a], oldText, out.tokens[b], out.text))
        return why = "a change outside function bodies", false;
    if (k == out.oldBodies.size())
      break;
    const Body& ob = out.oldBodies[k];
    const Body& nb = out.newBodies[k];
    if (!ob.v != !nb.v)
      return why = "a change outside function bodies", false; // (a function's body where a variable's initializer was)
    bool same = ob.close - ob.open == nb.close - nb.open;
    for (uint32_t x = 0; same && x <= ob.close - ob.open; ++x)
      same = sameToken(oldTokens[ob.open + x], oldText, out.tokens[nb.open + x], out.text);
    if (!same)
    {
      if ((!ob.eligible || !nb.eligible) && ob.v)
        return why = "a changed initializer of a variable typed by it (auto, decltype, an array of no bound), a template's, a thread_local's, or "
                     "one declaring something (a lambda)",
               false;
      if (!ob.eligible || !nb.eligible)
        return why = "a changed body with a deduced return type", false;
      // (A class or enumeration declared in it gets its scope when it is grafted, graftBodies; until
      // 2026-11-10 such a body was not incremental, the build from scratch: thread F's
      // ElectricNetworkValues::computeUsage under F5, 6 s.)
      out.changed.push_back(k);
    }
    a = ob.close + 1;
    b = nb.close + 1;
  }
  return true;
}

// tokenMap of a run of each version's tokens, a's from aFrom to before aTo and b's from bFrom to before bTo: map has the places
// of the run's tokens that both have (the others stay as they were in it).
static bool runMap(const std::vector<Token>& a, std::string_view ta, size_t aFrom, size_t aTo, const std::vector<Token>& b, std::string_view tb,
                   size_t bFrom, size_t bTo, std::vector<uint32_t>& map)
{
  while (aFrom < aTo && bFrom < bTo && sameToken(a[aFrom], ta, b[bFrom], tb))
    map[aFrom++] = uint32_t(bFrom++);
  while (aFrom < aTo && bFrom < bTo && sameToken(a[aTo - 1], ta, b[bTo - 1], tb))
    map[--aTo] = uint32_t(--bTo);
  int64_t N = int64_t(aTo - aFrom), M = int64_t(bTo - bFrom);
  if (N == 0 || M == 0)
    return true;
  auto same = [&](int64_t x, int64_t y) { return sameToken(a[aFrom + x], ta, b[bFrom + y], tb); };
  const int64_t maxD = std::min<int64_t>(N + M, 4000);
  int64_t offset = maxD + 1;
  std::vector<int64_t> v(size_t(2 * offset + 1), 0);
  std::vector<std::vector<int64_t>> trace;
  int64_t found = -1;
  for (int64_t d = 0; d <= maxD && found < 0; ++d)
  {
    if (int64_t(trace.size()) * (2 * offset + 1) > 64'000'000)
      return false;
    trace.push_back(v);
    for (int64_t k = -d; k <= d; k += 2)
    {
      int64_t x = (k == -d || (k != d && v[offset + k - 1] < v[offset + k + 1])) ? v[offset + k + 1] : v[offset + k - 1] + 1;
      int64_t y = x - k;
      while (x < N && y < M && same(x, y))
        ++x, ++y;
      v[offset + k] = x;
      if (x >= N && y >= M)
      {
        found = d;
        break;
      }
    }
  }
  if (found < 0)
    return false;
  // Back through the trace: the diagonal moves are the tokens the two versions share.
  int64_t x = N, y = M;
  for (int64_t d = found; d > 0; --d)
  {
    const std::vector<int64_t>& pv = trace[size_t(d)];
    int64_t k = x - y;
    int64_t prevK = (k == -d || (k != d && pv[offset + k - 1] < pv[offset + k + 1])) ? k + 1 : k - 1;
    int64_t prevX = pv[offset + prevK], prevY = prevX - prevK;
    while (x > prevX && y > prevY)
    {
      --x, --y;
      map[aFrom + size_t(x)] = uint32_t(bFrom + size_t(y));
    }
    x = prevX, y = prevY;
  }
  while (x > 0 && y > 0)
  {
    --x, --y;
    map[aFrom + size_t(x)] = uint32_t(bFrom + size_t(y));
  }
  return true;
}

bool tokenMap(const std::vector<Token>& a, std::string_view ta, const std::vector<Token>& b, std::string_view tb, std::vector<uint32_t>& map)
{
  map.assign(a.size(), UINT32_MAX);
  return runMap(a, ta, 0, a.size(), b, tb, 0, b.size(), map);
}

void collectFunctions(Span<Decl*> decls, Decl* container, bool inTemplate, std::vector<DeclaredFunction>& out,
                      std::vector<Decl*>& containers, std::vector<DeclaredMember>* members)
{
  for (Decl* d : decls)
  {
    if (!d)
      continue;
    bool templated = inTemplate || d->isTemplate || !d->templateParams.empty();
    // The enumeration of a `union enum`'s tags and the union that holds its alternatives, which the parser declares in it at its
    // own first token, are no containers of their own: a container is found by its first token's place (graftFunctions). Until
    // 2026-12-23 the typed union's was taken for one of them, and a function or a data member put in, taken out or changed
    // anywhere in its file was a build from scratch (spec kpp/server_class_of_a_typed_unions_alternative_given_a_member_is_incremental).
    const bool generated = container && container->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(container)->isTypedUnion &&
                           d->token == container->token;
    switch (d->kind)
    {
      case NodeKind::NamespaceDecl:
        containers.push_back(d);
        collectFunctions(static_cast<NamespaceDecl*>(d)->decls, d, inTemplate, out, containers, members);
        break;
      case NodeKind::ClassDecl:
        if (!generated)
          containers.push_back(d);
        collectFunctions(static_cast<ClassDecl*>(d)->members, d, templated, out, containers, members);
        break;
      case NodeKind::EnumDecl:
        if (!generated)
          containers.push_back(d);
        collectFunctions(static_cast<EnumDecl*>(d)->members, d, templated, out, containers, members);
        break;
      case NodeKind::FunctionDecl:
        out.push_back({static_cast<FunctionDecl*>(d), container, templated});
        break;
      case NodeKind::VariableDecl:
        if (members && (!container || container->kind == NodeKind::ClassDecl || container->kind == NodeKind::NamespaceDecl))
          members->push_back({static_cast<VariableDecl*>(d), container, templated});
        break;
      default:
        break;
    }
  }
}

void collectAside(Span<Decl*> decls, Decl* container, bool inTemplate, std::vector<DeclaredAside>& out)
{
  for (Decl* d : decls)
  {
    if (!d)
      continue;
    const bool templated = inTemplate || d->isTemplate || !d->templateParams.empty();
    if (d->kind == NodeKind::NamespaceDecl)
      collectAside(static_cast<NamespaceDecl*>(d)->decls, d, inTemplate, out);
    else if (d->kind == NodeKind::ClassDecl)
      collectAside(static_cast<ClassDecl*>(d)->members, d, templated, out);
    else if (d->kind == NodeKind::StaticAssertDecl || d->kind == NodeKind::EmptyDecl ||
             (d->kind == NodeKind::UsingAliasDecl && !(d->flags & DF_Implicit)))
      out.push_back({d, container, templated});
  }
}

bool plainAside(const DeclaredAside& d)
{
  if (d.templated || d.d->when || d.d->builtin || d.d->parent != d.container)
    return false;
  if (d.container && d.container->kind == NodeKind::ClassDecl)
  {
    auto* c = static_cast<const ClassDecl*>(d.container);
    if (c->keyword == Kw::union_ || c->isTypedUnion || c->lambda || !c->isDefinition || c->name.empty())
      return false;
  }
  if (d.d->kind == NodeKind::UsingAliasDecl)
    return static_cast<const UsingAliasDecl*>(d.d)->type && !d.d->filePrivate && !d.d->audience && !(d.d->attributes & ATTR_Deprecated);
  bool lambda = false;
  forEachNode(d.d, [&](Node* n) { lambda = lambda || n->kind == NodeKind::LambdaExpr; });
  return !lambda;
}

bool remapKeptFile(Build& kept, ParsedFile& file, const std::vector<uint32_t>& map, const std::unordered_set<Node*>& skip,
                   const std::unordered_set<const Decl*>& staleSources, const ParsedFile& fresh, std::string& why)
{
  kept.global->takeOut(skip);
  // The lambdas that the edit takes out or replaces and that are written in no function: an initializer's, and those in what declares
  // something, an alias's type (`using Less = decltype([](Item a, Item b) { ... });`), a data member's, a signature, a base clause. Their
  // closures go, and the functions that what their bodies declare belongs to (rebuildModules). (Until 2026-12-30 an initializer's alone:
  // a lambda edited in an alias kept its old code where a template's instance called it, SILENT, spec
  // kpp/server_lambda_that_only_its_type_makes_follows_its_edits.)
  auto lambdaGoes = [&](Node* n)
  {
    if (auto* l = n->kind == NodeKind::LambdaExpr ? static_cast<LambdaExpr*>(n) : nullptr; l && l->ownFunction)
      kept.replacedLambdas.insert(kept.replacedLambdas.end(), {l->closure, l->ownFunction});
  };
  for (Node* n : skip)
    lambdaGoes(n);
  // Names in the code carry numbers, not places: a lambda's closure its number in its file
  // (`f::__lambda_6c1f0e2a_1`), a local class or enumeration, an anonymous one and a class
  // specialization theirs (`f::Local@6c1f0e2a_3`, ClassDecl::number), a static local its number in its
  // function, a catch filter and a static initializer list the emission's. So a kept function an
  // edit only moved keeps its code (until 2026-11-10 they carried their tokens: an edit above a
  // local class, or above a template's static local, `try` or braced initializer, generated
  // the program in full, 6 s on the game). What the new parse numbers otherwise (a lambda or a
  // local type added or removed above it in its file) takes the new number here, and codegen runs
  // in full (its session keeps the types' names). An anonymous class's or enumeration's name is its number
  // (`struct { ... } x;`, `__anon6c1f0e2a_3`), which the code naming it looks up: renumbered, it is a build from scratch.
  std::unordered_map<uint32_t, ClassDecl*> freshClosures; // new token -> the new parse's closure there
  // (new token, which of the numbered declarations there) -> the new parse's number and name: the classes of
  // a `union enum` are three at one token.
  struct FreshNumber
  {
    uint32_t number;
    uint32_t name;
  };
  std::unordered_map<uint64_t, FreshNumber> freshNumbers;
  auto numberKey = [](uint32_t token, uint32_t occurrence) { return uint64_t(token) << 32 | occurrence; };
  auto isNumberedType = [](Node* n)
  {
    return (n->kind == NodeKind::ClassDecl || n->kind == NodeKind::EnumDecl) && numberOf(static_cast<Decl*>(n)) != UINT32_MAX;
  };
  auto nameOf = [](const Node* n)
  {
    const QualifiedName& name =
      n->kind == NodeKind::ClassDecl ? static_cast<const ClassDecl*>(n)->name : static_cast<const EnumDecl*>(n)->name;
    return name.empty() ? UINT32_MAX : name.last().symbol;
  };
  {
    std::unordered_map<uint32_t, uint32_t> occurrences;
    forEachNode(fresh.decls, [&](Node* n)
    {
      if (n->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(n)->lambda)
        freshClosures[n->token] = static_cast<ClassDecl*>(n);
      else if (isNumberedType(n))
        freshNumbers[numberKey(n->token, occurrences[n->token]++)] = {numberOf(static_cast<Decl*>(n)), nameOf(n)};
    });
  }
  // A kept closure takes the name the new parse gives the lambda at its new place: true when that
  // name is another.
  auto renameClosure = [&](ClassDecl* c)
  {
    if (!c->lambda || c->name.empty() || c->token >= map.size() || map[c->token] == UINT32_MAX)
      return false;
    auto it = freshClosures.find(map[c->token]);
    if (it == freshClosures.end() || it->second->name.empty() || it->second->name.last().symbol == c->name.last().symbol)
      return false;
    const_cast<NamePart&>(c->name.parts[c->name.parts.size() - 1]).symbol = it->second->name.last().symbol;
    return true;
  };
  // A kept class or enumeration takes the number the new parse gives it at its new place: true when
  // that number is another.
  bool renamed = false; // (an anonymous one renumbered)
  auto renumber = [&](Node* n, std::unordered_map<uint32_t, uint32_t>& occurrences)
  {
    auto* d = static_cast<Decl*>(n);
    uint32_t place = n->token < map.size() ? map[n->token] : UINT32_MAX;
    if (place == UINT32_MAX)
      return false;
    auto it = freshNumbers.find(numberKey(place, occurrences[place]++));
    if (it == freshNumbers.end() || it->second.number == numberOf(d))
      return false;
    renamed = renamed || it->second.name != nameOf(n);
    setNumber(d, it->second.number);
    return true;
  };
  // The instances' copies of the file's nodes, and which are of what the edit replaced or took out (old): not the new
  // version's, their tokens are not mapped. A template's instance whose body is copied anew (staleSources), one of a declaration
  // taken out (skip), and a generic lambda's call operator whose closure is a node of a replaced body or of a declaration taken
  // out, or of an old copy (a generic lambda in a function template's instance, or in a generic lambda): its record goes once
  // nothing asks for it (dropUnusedInstances; the new version's lambda is another closure, with records of its own). Until
  // 2026-12-14 such a lambda's copy was mapped as a kept node: an edit inside a generic lambda (`x * 2` -> `x * 3`), or a
  // function holding one taken out, was "a kept node's token has no place in the new version", a build from scratch, and a
  // function holding one whose result type changed was "a lambda or a local type was renumbered" (the old closure took the name
  // of the new function's), codegen in full. And a copy of a declaration an old copy holds: a class declared in a function's
  // body is the copy's own class (localTypesOfCopy), so the copy of its data member's default initializer that constant
  // evaluation of the copy read (Walker's constInitializerOf), or a copy of its member function's body the evaluator ran, is of
  // the old copy's member. Until 2026-12-14 those were mapped as kept nodes: an edit of the initializer (`i32 n = 0;` -> `= 1;`
  // in a constexpr function's local class) was "a kept node's token has no place in the new version" (the edit fuzzer, seed 131).
  std::vector<std::pair<Node*, const Decl*>> copies;
  kept.global->forgetConstantsCopies(); // (those of what constants run are made anew, none of them mapped)
  kept.global->forEachInstanceCopy(file, [&](Node* copy, const Decl* source) { copies.push_back({copy, source}); });
  // (and the lambdas of the types that the file writes, where a copy of their own was typed: the closure that such a copy made is a type
  // of the program, whose call operator is emitted from its nodes)
  const size_t instanceCopies = copies.size();
  kept.global->forEachSignatureLambda(file, [&](LambdaExpr* copy, const Decl* written)
  {
    copies.push_back({copy, written});
    return true;
  });
  std::vector<bool> old(copies.size(), false);
  {
    auto closureOf = [](Node* copy) -> Decl*
    {
      return copy->kind == NodeKind::LambdaExpr ? static_cast<LambdaExpr*>(copy)->closure : nullptr;
    };
    std::vector<size_t> found;
    for (size_t c = 0; c < copies.size(); ++c)
    {
      auto [copy, source] = copies[c];
      if (Decl* closure = closureOf(copy); closure && skip.count(closure))
        kept.closureInstancesGone = true;
      else if (!staleSources.count(source) && !(source && skip.count(const_cast<Decl*>(source))))
        continue;
      old[c] = true;
      found.push_back(c);
    }
    // And a copy of a member of a class that a body declares, once that body, or the copy of it that declared the class, is the program's
    // no more: an edit before this one replaced it, or took its instance's last use out. Nothing can name the member now: its copies go.
    // Until 2026-12-24 they stayed, their tokens those of a text before the last: the second edit in a row of a function template that
    // declares a struct (`struct Sum { i64 value = 1; };`), or one after its last use had gone, was "a kept node's token has no place in the
    // new version", a build from scratch (spec kpp/server_template_that_declares_a_struct_edited_again_and_again_is_incremental).
    auto inBody = [](const Decl* d)
    {
      while (d && d->kind != NodeKind::FunctionDecl)
        d = d->parent;
      return d != nullptr;
    };
    std::vector<size_t> ofLocalClass;
    for (size_t c = 0; c < copies.size(); ++c)
      if (const Decl* source = copies[c].second; !old[c] && source && source->parent && source->parent->kind == NodeKind::ClassDecl && inBody(source->parent))
        ofLocalClass.push_back(c);
    if (!ofLocalClass.empty())
    {
      std::unordered_set<const Node*> declared;
      auto note = [&](Node* n)
      {
        if (n->kind == NodeKind::VariableDecl || n->kind == NodeKind::FunctionDecl)
          declared.insert(n);
      };
      forEachNode(file.decls, note);
      for (auto& [copy, source] : copies)
        forEachNode(copy, note);
      std::vector<const Decl*> gone;
      for (size_t c : ofLocalClass)
        if (!declared.count(copies[c].second))
        {
          old[c] = true;
          found.push_back(c);
          gone.push_back(copies[c].second);
        }
      if (!gone.empty() && !kept.global->takeOutInitializerCopies(gone, why))
        return false;
    }
    // (then the copies of what the old copies hold, until no more are found: a lambda's whose closure is theirs, one whose
    // source is a declaration of theirs)
    std::unordered_set<const Node*> inOld;
    while (!found.empty())
    {
      bool left = false;
      for (size_t c = 0; c < copies.size() && !left; ++c)
        left = !old[c];
      if (!left)
        break;
      for (size_t c : found)
        forEachNode(copies[c].first, [&](Node* n)
        {
          if (Decl* closure = closureOf(n))
            inOld.insert(closure);
          else if (n->kind >= NodeKind::NamespaceDecl && n->kind <= NodeKind::ImportDecl)
            inOld.insert(n);
        });
      found.clear();
      for (size_t c = 0; c < copies.size(); ++c)
      {
        if (old[c])
          continue;
        auto [copy, source] = copies[c];
        if (Decl* closure = closureOf(copy); closure && inOld.count(closure))
          kept.closureInstancesGone = true;
        else if (!(source && inOld.count(source)))
          continue;
        old[c] = true;
        found.push_back(c);
      }
    }
  }
  for (size_t c = 0; c < copies.size(); ++c)
    if (old[c])
      kept.oldCopies.insert(copies[c].first);
  for (size_t c = instanceCopies; c < copies.size(); ++c)
    if (old[c])
      forEachNode(copies[c].first, lambdaGoes);
  kept.global->forEachSignatureLambda(file, [&](LambdaExpr* copy, const Decl*) { return !kept.oldCopies.count(copy); });
  bool renumbered = false;
  auto followNumbers = [&](Node* n, std::unordered_map<uint32_t, uint32_t>& occurrences)
  {
    if (n->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(n)->lambda)
      renumbered = renameClosure(static_cast<ClassDecl*>(n)) || renumbered;
    else if (isNumberedType(n))
      renumbered = renumber(n, occurrences) || renumbered;
  };
  // Everywhere in the file (a closure in a global's initializer, a default member initializer, a
  // default argument: the instances made from it carry its name,
  // `FunctionImpl<int32, int32>::call<__lambda_6c1f0e2a_2>`), and in the instances' own copies.
  {
    std::unordered_map<uint32_t, uint32_t> occurrences;
    forEachNode(file.decls, [&](Node* n)
    {
      if (!skip.count(n))
        followNumbers(n, occurrences);
    });
  }
  for (size_t c = 0; c < copies.size(); ++c)
    if (!old[c])
    {
      std::unordered_map<uint32_t, uint32_t> occurrences;
      forEachNode(copies[c].first, [&](Node* n) { followNumbers(n, occurrences); });
    }
  if (renamed)
    return why = "an anonymous class or enumeration was renumbered (its name is its number in the file)", false;
  if (renumbered)
    kept.positionalCodegenInFull = true;
  // The kept tokens an edit moved (below the edit, or on a reformatted line): their lines and columns, which code holds where
  // it is a position (an assert's, a check's, a test call's, a caller location's: codegen emits again what holds one that
  // moved, its Shared::Definition::positions, in every build: until 2026-11-11 without --debug-info a kept function's assert
  // said the line it had before the edit, the sanitizer thread's report), and with --debug-info their lines, which a kept
  // function's text has (DISubprogram, its DILocations): emitted again, for that alone (its callers' code is not touched:
  // inlined code carries no lines of its callee). Until 2026-11-10 its lines went stale unless an edit happened to run
  // codegen in full. Each kept line's line after the edit is the file's line map, which patches the kept objects' line tables
  // and assert lines; a line whose tokens went to two lines has none.
  std::vector<bool> lineMoved(file.tokens->size(), false); // (each kept token's: its line is another now)
  {
    const std::vector<Token>& before = *file.tokens;
    const std::vector<Token>& after = *fresh.tokens;
    LineStarts oldLines(file.text), newLines(fresh.text);
    std::vector<std::pair<uint32_t, uint32_t>> lines;
    std::vector<uint32_t> columnsMoved;
    bool anyMoved = false;
    for (size_t t = 0; t < before.size() && t < map.size(); ++t)
      if (map[t] != UINT32_MAX && map[t] < after.size())
      {
        uint32_t from = uint32_t(oldLines.line(before[t].offset)), to = uint32_t(newLines.line(after[map[t]].offset));
        lineMoved[t] = from != to;
        anyMoved = anyMoved || lineMoved[t];
        lines.push_back({from, to});
        if (oldLines.column(before[t].offset) != newLines.column(after[map[t]].offset))
          columnsMoved.push_back(from);
      }
    if (anyMoved || !columnsMoved.empty())
    {
      std::sort(lines.begin(), lines.end());
      lines.erase(std::unique(lines.begin(), lines.end()), lines.end());
      std::vector<std::pair<uint32_t, uint32_t>> single;
      for (size_t i = 0; i < lines.size(); ++i)
        if ((i == 0 || lines[i - 1].first != lines[i].first) && (i + 1 == lines.size() || lines[i + 1].first != lines[i].first))
          single.push_back(lines[i]);
      std::sort(columnsMoved.begin(), columnsMoved.end());
      columnsMoved.erase(std::unique(columnsMoved.begin(), columnsMoved.end()), columnsMoved.end());
      if (anyMoved)
      {
        std::error_code ec;
        std::string path = std::filesystem::absolute(file.path, ec).string(); // (as codegen's debugFileOf names it)
        if (ec)
          path = file.path;
        kept.lineMaps.push_back({path, single});
      }
      kept.movedPositions.push_back({&file, std::move(single), std::move(columnsMoved), false});
    }
  }
  if (kept.options.debugInfo)
  {
    const std::vector<Token>& before = *file.tokens;
    std::vector<DeclaredFunction> functions;
    std::vector<Decl*> containers;
    collectFunctions(file.decls, nullptr, false, functions, containers);
    // (the member functions of a class declared in a function go with it: its emission owns them)
    // A defaulted function (`virtual ~Base() = default;`) has no body, but its code is at its declaration's line: emitted
    // again as an instance of it is (codegen's instanceOfEdited). Until 2026-12-13 it kept the line of the build
    // before, after a line added above its class (--verify-incremental with --debug-info: "what it wrote differs"; spec
    // kpp/server_defaulted_function_after_lines_added_above_has_its_line_now).
    for (const DeclaredFunction& d : functions)
    {
      if (d.f->body ? skip.count(d.f->body) != 0 : !(d.f->flags & DF_Default))
        continue;
      uint32_t last = std::min<uint32_t>(d.f->endToken, uint32_t(before.size()));
      for (uint32_t t = d.f->token; t < last; ++t)
        if (lineMoved[t])
        {
          kept.movedLines.push_back(d.f);
          break;
        }
    }
  }
  bool lost = false;
  std::unordered_set<Node*> done;
  auto remap = [&](Node* n)
  {
    if (skip.count(n) || !done.insert(n).second)
      return;
    remapNodeTokens(n, [&](uint32_t t)
    {
      if (t < map.size() && map[t] != UINT32_MAX)
        return map[t];
      lost = true;
      return t;
    });
  };
  // A structured binding's hidden variables of a tuple-like object (Walker::tupleBindings: `get<0>(object)` at its name), which
  // its walk made and the tree does not hold: their tokens move with the names, a function's and an instance's copy's alike
  // (with --debug-info a binding is declared at its hidden variable's line). Until 2026-12-13 they kept the tokens they had:
  // read against the new text after lines added above, a kept instance's bindings were declared lines above them, and a
  // function's too until its walk again (spec kpp/server_structured_binding_after_lines_added_above_is_declared_at_its_line).
  // (Not `get<i>`'s index, a token of the resolver's own file of indices.)
  auto remapHidden = [&](Node* n)
  {
    if (n->kind != NodeKind::VariableDecl || skip.count(n))
      return;
    for (Expr* b : static_cast<VariableDecl*>(n)->structuredBindings)
      if (Decl* h = b->kind == NodeKind::NameExpr ? static_cast<NameExpr*>(b)->resolved : nullptr;
          h && h->kind == NodeKind::VariableDecl && static_cast<VariableDecl*>(h)->tupleBinding)
        forEachNode(h, [&](Node* m)
        {
          const ParsedFile* in = m->kind == NodeKind::LiteralExpr ? static_cast<LiteralExpr*>(m)->file : nullptr;
          if (!in || in == &file)
            remap(m);
        });
  };
  forEachNode(file.decls, remap);
  forEachNode(file.decls, remapHidden);
  // A false `when`'s absent declarations, which the walk over the tree does not reach: their tokens
  // move too (the names stay in the index; sameDropped made sure they are the same).
  for (Decl* d : file.absentDecls)
    forEachNode(d, remap);
  for (const ParsedFile::DeclarationCondition& c : file.declarationConditions)
    forEachNode(c.condition, remap); // (of a class taken out: its tokens are lost, and the build is one from scratch)
  forEachNode(file.decls, [&](Node* n)
  {
    if (n->kind == NodeKind::ClassDecl)
      for (Decl* m : static_cast<ClassDecl*>(n)->absentMembers)
        forEachNode(m, remap);
  });
  for (size_t c = 0; c < copies.size(); ++c)
    if (!old[c])
    {
      forEachNode(copies[c].first, remap);
      forEachNode(copies[c].first, remapHidden);
    }
  // The checker's errors and warnings in the file move with its tokens: one a unit not walked or checked again reported (an
  // instance kept with its warning) says where it is now; one in a replaced body is marked lost, and its unit, done again,
  // reports it anew (one left after the rewalk makes the build one from scratch, GlobalScope::checkerPlaceLost). Until
  // 2026-12-13 they kept their tokens of the file before the edit: after a data member added above a template, its kept
  // instance's warning said an earlier line in a build that succeeded.
  kept.global->moveCheckerPlaces(&file, [&](uint32_t& token)
  {
    if (token < map.size())
      token = map[token] != UINT32_MAX ? map[token] : GlobalScope::lostStatsPlace;
  });
  // So do the places in the file that kept messages name, in any file (`no sized takes (Holder*): with T = Holder, its
  // constraints are not satisfied (sized.kpp:3)`, reported by a walk of another file not done again): a place is a token's line
  // (and column, with --diagnostic-columns), now its new token's; one without a column moves when each token of its line is
  // kept, on one line now. Until 2026-12-13 they kept their lines: after lines added above sized(), the server's build said
  // `sized.kpp:3` where a build from scratch said `sized.kpp:6` (the edit fuzzer, seed 59).
  {
    const std::vector<Token>& before = *file.tokens;
    const std::vector<Token>& after = *fresh.tokens;
    LineStarts was(file.text), now(fresh.text);
    auto stays = [&](size_t t) { return t < map.size() && map[t] != UINT32_MAX && map[t] < after.size(); };
    auto tokenAt = [&](size_t offset) // (the first token at or past offset)
    {
      auto first = std::lower_bound(before.begin(), before.end(), offset, [](const Token& t, size_t o) { return t.offset < o; });
      return size_t(first - before.begin());
    };
    kept.global->moveMessagePlaces(file.path, [&](size_t& line, size_t& column)
    {
      if (line == 0 || line > was.size())
        return false;
      size_t start = was[line - 1], end = line < was.size() ? was[line] : file.text.size() + 1;
      if (column)
      {
        size_t t = tokenAt(start + column - 1);
        if (t >= before.size() || before[t].offset != start + column - 1 || !stays(t))
          return false;
        line = now.line(after[map[t]].offset);
        column = now.column(after[map[t]].offset);
        return true;
      }
      size_t moved = 0;
      for (size_t t = tokenAt(start); t < before.size() && before[t].offset < end; ++t)
      {
        if (!stays(t) || (moved && now.line(after[map[t]].offset) != moved))
          return false;
        moved = now.line(after[map[t]].offset);
      }
      line = moved;
      return moved != 0;
    });
  }
  for (ParsedFile::AudienceList& list : file.audienceLists)
    for (ParsedFile::AudienceList::Name& n : list.names)
      if (n.token < map.size() && map[n.token] != UINT32_MAX)
        n.token = map[n.token];
  // A class an elaborated type specifier of the file declared (`class Cache* getCache();`, declareElaborated) is no node of its
  // declarations: it is at its specifier's place, which moved with them.
  for (ParsedFile::ElaboratedName& e : file.elaboratedNames)
    if (e.declared && !skip.count(e.type))
    {
      e.declared->token = e.type->token;
      e.declared->endToken = e.type->token + 1;
    }
  if (lost)
    return why = "a kept node's token has no place in the new version", false;
  // The edit's runs of kept tokens, by their offsets (ParsedFile::edits): what code keeps as an offset of the file (a kept
  // instance's "requested here" note, codegen's RequestStep) is where they took its token. A token the edit replaced, or one
  // a node of a replaced body or a dropped declaration is at (a statement there asks for what its new version may not), ends
  // a run, and has no place now.
  {
    const std::vector<Token>& before = *file.tokens;
    const std::vector<Token>& after = *fresh.tokens;
    std::vector<bool> replacedAt(before.size(), false);
    for (Node* n : skip)
      if (n->token < before.size())
        replacedAt[n->token] = true;
    auto stays = [&](size_t t) { return t < map.size() && map[t] != UINT32_MAX && map[t] < after.size() && !replacedAt[t]; };
    std::vector<ParsedFile::OffsetRun> runs;
    for (size_t t = 0; t < before.size(); ++t)
    {
      if (!stays(t))
        continue;
      uint32_t from = before[t].offset, at = after[map[t]].offset;
      if (!runs.empty() && t > 0 && stays(t - 1) && map[t] == map[t - 1] + 1 && runs.back().at + (from - runs.back().from) == at)
        runs.back().to = from + 1;
      else
        runs.push_back({from, from + 1, at});
    }
    file.edits.push_back(std::move(runs));
  }
  return true;
}

// Whether a node is a class (a lambda's closure is none here) or an enumeration that a function's definition declares.
static bool declaresLocalType(const Node* n)
{
  return (n->kind == NodeKind::ClassDecl && !static_cast<const ClassDecl*>(n)->lambda) || n->kind == NodeKind::EnumDecl;
}

// Where a node that goes declares a type: code generation's layout and names of it go too, and what it made of it (Build::droppedClasses).
static void dropTypeOf(Build& kept, Node* n)
{
  if (!declaresLocalType(n))
    return;
  auto* d = static_cast<Decl*>(n);
  if (n->kind == NodeKind::EnumDecl)
    kept.droppedClasses.push_back(kept.global->types().enumType(d));
  else if (static_cast<ClassDecl*>(n)->isDefinition && d->templateParams.empty())
    kept.droppedClasses.push_back(kept.global->types().classType(d, {}));
}

// Makes n, a node of a new parse, the kept file's: a declaration, the function of a lambda (which no walk comes to: LambdaExpr::
// ownFunction) and what is read by its file's tokens, a literal's spelling and a decltype's expression. What is declared in
// parsedIn, a function, a class, an enumeration or a namespace of the new parse (null: the file), is declared in keptIn.
static void takeNode(Node* n, ParsedFile& file, const Decl* parsedIn, Decl* keptIn)
{
  auto take = [&](Decl* d)
  {
    d->file = &file;
    if (d->parent == parsedIn)
      d->parent = keptIn;
  };
  if (n->kind > NodeKind::PackType && n->kind <= NodeKind::ImportDecl)
    take(static_cast<Decl*>(n));
  else if (n->kind == NodeKind::LambdaExpr && static_cast<LambdaExpr*>(n)->ownFunction)
    take(static_cast<LambdaExpr*>(n)->ownFunction);
  else if (n->kind == NodeKind::LiteralExpr)
    static_cast<LiteralExpr*>(n)->file = &file;
  else if (n->kind == NodeKind::DecltypeType)
    static_cast<DecltypeType*>(n)->file = &file;
}

// Gives kept function keptF the definition of newF, the same function in the file's new parse (its tokens keptF's file's once the
// graft is done): the definition's declarations (locals, lambdas' closures) are the kept file's now, and their parent the kept
// function where it was the new parse's. A class or enumeration the new definition declares gets its scope
// (GlobalScope::indexGraftedBody), and the old one's are types no code names now: their layouts and names go in codegen
// (droppedClasses), so does what was made of them (rebuildLLVM finds it by its declarations: their parent is a replaced
// function), and what is made of the new ones is made as from scratch, by their first use.
static void graftDefinition(Build& kept, ParsedFile& file, FunctionDecl* keptF, FunctionDecl* newF)
{
  forEachDefinitionNode(keptF, [&](Node* n) { dropTypeOf(kept, n); });
  keptF->body = newF->body;
  keptF->ctorInits = newF->ctorInits;
  keptF->endToken = newF->endToken;
  keptF->declaresTypes = newF->declaresTypes;
  keptF->numberingTag = newF->numberingTag; // (the tag its lambdas and types are named by: of its tokens before its `{`)
  std::vector<LambdaExpr*> templateLambdas; // (`[]<u32 N>`: told once their parameters are the kept function's)
  forEachDefinitionNode(keptF, [&](Node* n)
  {
    takeNode(n, file, newF, keptF);
    if (n->kind == NodeKind::LambdaExpr && !static_cast<LambdaExpr*>(n)->templateParams.empty())
      templateLambdas.push_back(static_cast<LambdaExpr*>(n));
  });
  kept.global->indexGraftedBody(keptF);
  if (!templateLambdas.empty())
    kept.global->classifyLambdaTemplateParams(templateLambdas);
}

// The kept instance statistics' places in file i (an instance of a template it declares) move with its tokens (and each instance
// walk's own, from which the total may be made again); one in a replaced body or a declaration taken out has no place in the new
// text: it is marked lost. It is an instance's of the template whose body this is, and that instance is checked again and its
// statistics with it (an unresolved name's place, after an error typed into a template's body and fixed: kovarex, 2026-11-20,
// the game's LuaHelper::pushContainer); one left after the rewalk makes the build one from scratch (incrementalBuild,
// GlobalScope::instanceStatsPlaceLost).
static void moveStatisticsPlaces(Build& kept, size_t i, const std::vector<uint32_t>& map)
{
  const ParsedFile* file = kept.parsed[i].get();
  auto moved = [&](uint32_t& token)
  {
    if (token < map.size() && map[token] != UINT32_MAX)
      token = map[token];
    else
      token = GlobalScope::lostStatsPlace;
  };
  for (auto& [symbol, where] : kept.instanceStats.unresolvedFirst)
    if (where.file == file)
      moved(where.token);
  for (auto& [symbol, where] : kept.instanceStats.missingMembersFirst)
    if (where.file == file)
      moved(where.token);
  for (auto& [key, site] : kept.instanceStats.why)
    if (site.file == file)
      moved(site.token);
  kept.global->forEachInstanceStatsPlace(file, moved);
}

// The nodes of a function's old definition or a variable's old initializer, which have no place in the new text, and the declaration, whose copies
// (a template's instances, what the evaluator read of the initializer: GlobalScope::takeOutInitializerCopies) are made anew or go.
static void dropReplaced(const Body& was, std::unordered_set<Node*>& dropped, std::unordered_set<const Decl*>& stale)
{
  auto drop = [&](Node* n) { dropped.insert(n); };
  Decl* d = was.f;
  if (was.v)
  {
    d = was.v;
    forEachInitializerNode(was.v, drop);
  }
  else
    forEachDefinitionNode(was.f, drop);
  stale.insert(d);
  d->endToken = 0; // (its last token was the old one's: the new declaration's end is set with the graft)
}

// A kept variable takes the initializer of its new version, whose nodes are the kept file's now (a literal's spelling and a
// decltype's walk read its tokens). The variable's readers are found by its name and by what the evaluator read (incrementalBuild).
static void graftInitializer(ParsedFile& file, VariableDecl* keptV, VariableDecl* newV)
{
  keptV->init = newV->init;
  keptV->bracedInit = newV->bracedInit;
  keptV->endToken = newV->endToken;
  if (keptV->init->kind == NodeKind::FunctionalCastExpr && static_cast<FunctionalCastExpr*>(keptV->init)->type == newV->type)
    static_cast<FunctionalCastExpr*>(keptV->init)->type = keptV->type; // (`T x(args)`: the cast shares the declaration's type)
  forEachInitializerNode(keptV, [&](Node* n) { takeNode(n, file, newV, keptV); });
}

// What an edit put in, the new parse's tokens from first to last, may hold a cast that only the resolver tells from a subtraction, `(HANDLE)
// -1` (ParsedFile::castCandidates): each with the declaration it is in now, which is `in`, a kept one, where the new parse has it in a
// declaration that starts before first (the function whose body this is, the class or the namespace around it; null: the top level), for
// GlobalScope::decideCasts once every file's names are indexed. Until 2026-12-23 an edit of a function that holds one anywhere was a build from
// scratch, and a data member put in with one in its initializer was an error: "taking the address of Small" (spec
// kpp/server_cast_of_a_signed_operand_in_new_code_is_incremental).
static void castsPutIn(const ParsedFile& parsed, uint32_t first, uint32_t last, Decl* in, std::vector<std::pair<BinaryExpr*, Decl*>>& casts)
{
  for (auto& [b, where] : parsed.castCandidates)
    if (b->token >= first && b->token <= last)
      casts.push_back({b, where && where->token >= first ? where : in});
}

bool graftBodies(Build& kept, ChangedFile& c, std::string& why)
{
  size_t i = c.index;
  ParsedFile& file = *kept.parsed[i];
  // Each old token's place: around the bodies the tokens are the same, one by one, and so in the bodies that are (bodiesOnly); a
  // changed one's by a diff of its two versions. (Until 2026-12-22 by a diff of the whole file, which can give a token another
  // place than its own where the text repeats: with functions edited one after another, a kept one's last `}` the next one's.)
  const std::vector<Token>& oldTokens = kept.lexed[i].tokens;
  std::vector<uint32_t> map(oldTokens.size(), UINT32_MAX);
  std::vector<bool> isChanged(c.oldBodies.size(), false);
  for (size_t k : c.changed)
    isChanged[k] = true;
  for (size_t k = 0, from = 0, to = 0; k <= c.oldBodies.size(); ++k)
  {
    const size_t end = k < c.oldBodies.size() ? (isChanged[k] ? c.oldBodies[k].open : c.oldBodies[k].close + 1) : oldTokens.size();
    while (from < end)
      map[from++] = uint32_t(to++);
    if (k < c.oldBodies.size() && isChanged[k])
    {
      // (not found, or too much to compare: no token of the old body has a place, as its nodes have none)
      runMap(oldTokens, kept.files[i].text, c.oldBodies[k].open, c.oldBodies[k].close + 1, c.tokens, c.text, c.newBodies[k].open,
             c.newBodies[k].close + 1, map);
      from = c.oldBodies[k].close + 1;
      to = c.newBodies[k].close + 1;
    }
  }
  std::unordered_set<Node*> replaced; // the old bodies' nodes: dropped, not pointed anywhere
  // Templates whose instances are copied anew, and variables whose initializers' copies the evaluator read go
  // (GlobalScope::takeOutInitializerCopies): those copies are not mapped to the new tokens.
  std::unordered_set<const Decl*> stale;
  for (size_t k : c.changed)
    dropReplaced(c.oldBodies[k], replaced, stale);
  if (!remapKeptFile(kept, file, map, replaced, stale, *c.parsed, why))
    return false;
  for (size_t k : c.changed)
  {
    const Body &was = c.oldBodies[k], &now = c.newBodies[k];
    castsPutIn(*c.parsed, now.open, now.close, was.v ? was.v->parent : was.f, c.casts);
  }
  for (size_t k : c.changed)
    if (c.oldBodies[k].v)
      graftInitializer(file, c.oldBodies[k].v, c.newBodies[k].v);
    else
      graftDefinition(kept, file, c.oldBodies[k].f, c.newBodies[k].f);
  kept.files[i].text = std::move(c.text);
  kept.lexed[i].tokens = std::move(c.tokens);
  kept.lexed[i].lineCount = c.lexed.lineCount;
  kept.lexed[i].errorCount = c.lexed.errorCount;
  file.text = kept.files[i].text;
  file.tokens = &kept.lexed[i].tokens;
  file.diagnostics = c.parsed->diagnostics; // (inside bodies: errorsInBodies)
  file.declCount = c.parsed->declCount;
  file.functionBodies = c.parsed->functionBodies;
  file.droppedTokens = c.parsed->droppedTokens; // (the language server's inactive code, by the new tokens)
  file.testSuites = c.parsed->testSuites;
  file.structRule = c.parsed->structRule; // (by the new tokens; the walk reports them)
  file.kppWords = c.parsed->kppWords;
  file.hasTestCode = c.parsed->hasTestCode;
  file.programMainOffset = c.parsed->programMainOffset;
  file.nodeCount = c.parsed->nodeCount;
  file.arenaBytesReported = c.parsed->arena.bytesAllocated();
  kept.grafts.push_back(std::move(c.parsed)); // its arena holds the new bodies
  moveStatisticsPlaces(kept, i, map);
  return true;
}

uint32_t memberEnd(const VariableDecl* v, const std::vector<Token>& tokens)
{
  uint32_t e = v->endToken;
  if (e < tokens.size() && tokens[e].is(P::Semi))
    ++e;
  return e;
}

// A concept (`concept Sized = requires (T& t) { size(t); };`): a constant with no type, which codegen never emits. What it
// says is the resolver's, its constraint checks', so its walk reading an edited or changed name gives codegen nothing to emit
// again.
bool isConcept(const Decl* d)
{
  return d->kind == NodeKind::VariableDecl && !static_cast<const VariableDecl*>(d)->type && !d->templateParams.empty();
}

bool plainDataMember(const DeclaredMember& d)
{
  VariableDecl* v = d.v;
  if (!d.container || d.container->kind != NodeKind::ClassDecl)
    return false;
  ClassDecl* c = static_cast<ClassDecl*>(d.container);
  return !(d.templated || c->isTemplate || !c->templateParams.empty() || c->keyword == Kw::union_ || c->isTypedUnion || c->lambda ||
           !c->isDefinition || c->name.empty() || (v->flags & (DF_Static | DF_Typedef | DF_Friend)) || v->name.parts.size() != 1 ||
           !v->structuredBindings.empty());
}

// A class whose members come and go one by one: no template or one's member, no union, none of the parser's own.
static bool plainContainer(const Decl* container)
{
  if (!container || container->kind != NodeKind::ClassDecl)
    return false;
  const ClassDecl* c = static_cast<const ClassDecl*>(container);
  return !c->isTemplate && c->templateParams.empty() && c->keyword != Kw::union_ && !c->isTypedUnion && !c->lambda && !c->isClosure && c->isDefinition &&
         !c->name.empty();
}

// Whether class `c` is a template or is in one (DeclaredFunction::templated is true of a function template too).
static bool inClassTemplate(const Decl* c)
{
  for (; c; c = c->parent)
    if (c->kind == NodeKind::ClassDecl && (c->isTemplate || !c->templateParams.empty()))
      return true;
  return false;
}

// (Until 2026-12-30 a constexpr one alone, with its type written out and no lambda in its initializer: any other put in, taken out or given
// another type was a build from scratch, spec kpp/server_static_members_put_in_and_taken_out_are_incremental.)
bool plainStaticMember(const DeclaredMember& d, const std::vector<Token>& tokens, const std::vector<const DeclaredMember*>& same)
{
  const VariableDecl* v = d.v;
  if (d.templated || !plainContainer(d.container) || v->parent != d.container || !(v->flags & DF_Static) ||
      (v->flags & (DF_Typedef | DF_Friend | DF_ThreadLocal | DF_Extern)) || v->isTemplate || !v->templateParams.empty() ||
      v->name.parts.size() != 1 || !v->structuredBindings.empty() || v->when || v->builtin || v->tupleBinding)
    return false;
  for (const DeclaredMember* other : same)
    if (other != &d && other->v->token == v->token)
      return false;
  return v->init ? initializerStart(v, tokens, false) != UINT32_MAX : !(v->flags & DF_Constexpr);
}

bool plainVariable(const DeclaredMember& d, const std::vector<Token>& tokens, const std::vector<const DeclaredMember*>& same)
{
  VariableDecl* v = d.v;
  if ((d.container && d.container->kind != NodeKind::NamespaceDecl) || d.templated || v->isTemplate || !v->templateParams.empty() ||
      v->parent != d.container || (v->flags & (DF_Static | DF_Typedef | DF_Friend | DF_ThreadLocal | DF_Extern | DF_ExternC)) ||
      v->name.parts.size() != 1 || !v->structuredBindings.empty() || v->when || v->builtin || v->audience || v->tupleBinding ||
      (v->attributes & ATTR_Deprecated))
    return false;
  for (const DeclaredMember* other : same)
    if (other != &d && other->v->token == v->token)
      return false;
  return v->init ? initializerStart(v, tokens, false) != UINT32_MAX : !(v->flags & DF_Constexpr);
}

// A declaration's first token with the attributes written before it (`[[nodiscard]] int f()`, a test's registration
// `[[maybe_unused]] [[__kpp_startup]] void ...`: parseTest) and the `private` of a file's top-level one (`private i32
// helper()`, `[[noreturn]] private void fail()`: design.md 15), which its node's token is after.
uint32_t withAttributes(const std::vector<Token>& tokens, uint32_t start)
{
  for (bool more = true; more && start <= tokens.size();)
  {
    more = false;
    if (start >= 1 && tokens[start - 1].is(Kw::private_))
    {
      --start;
      more = true;
      continue;
    }
    // (`private(package)`, `private(Inserter::update, Belt::operator())`: design.md 15)
    if (start >= 4 && tokens[start - 1].is(P::RParen))
    {
      uint32_t open = start - 1, depth = 1;
      while (open > 0 && depth > 0)
      {
        --open;
        if (tokens[open].is(P::RParen))
          ++depth;
        else if (tokens[open].is(P::LParen))
          --depth;
      }
      if (open == 0 || !tokens[open - 1].is(Kw::private_))
        break;
      start = open - 1;
      more = true;
      continue;
    }
    if (start < 4 || !tokens[start - 1].is(P::RBracket) || !tokens[start - 2].is(P::RBracket))
      break;
    uint32_t k = start - 2, depth = 2;
    while (k > 0 && depth > 0)
    {
      --k;
      if (tokens[k].is(P::RBracket))
        ++depth;
      else if (tokens[k].is(P::LBracket))
        --depth;
    }
    if (depth != 0 || k + 1 >= tokens.size() || !tokens[k].is(P::LBracket) || !tokens[k + 1].is(P::LBracket))
      break;
    start = k;
    more = true;
  }
  return start;
}

// A function's first token: withAttributes', or the `template` of its own template header (`template <typename T> T twice(T x)`,
// whose node's token is its result type's), with what withAttributes takes before that.
uint32_t declarationStart(const std::vector<Token>& tokens, const FunctionDecl* f)
{
  uint32_t start = withAttributes(tokens, f->token);
  if (f->templateParams.empty() || !f->templateParams[0])
    return start;
  uint32_t first = f->templateParams[0]->token;
  if (first < 2 || first > start || first > tokens.size() || !tokens[first - 1].is(P::Less) || !tokens[first - 2].is(Kw::template_))
    return start;
  return withAttributes(tokens, first - 2);
}

// What a plain function and a plain function template are: none of the kinds whose readers need not name it (the flags but
// those allowed), and a name of its own. What its body gives, its deduced result (`auto`), a constant that ran it, a class it declares
// and returns, is had by what names it, or by what the evaluator ran it for (incrementalBuild). (Until 2026-12-30 a constexpr one, and one
// with an `auto`, a `decltype` or a class of its body's, was a build from scratch when it came, went or changed, an `auto` function with
// each edit of its body: specs kpp/server_constexpr_functions_put_in_and_taken_out_are_incremental,
// kpp/server_functions_whose_body_gives_their_type_are_incremental.)
bool plainShape(const FunctionDecl* f, uint32_t allowed)
{
  const uint32_t excluded = (DF_Virtual | DF_Override | DF_Pure | DF_Constructor | DF_Destructor | DF_Conversion | DF_Friend | DF_Specialization | DF_ExternC) &
                            ~allowed;
  return !(f->flags & excluded) && !f->name.empty() && !f->name.last().special && f->objectArgs.empty();
}

bool plainFunction(const DeclaredFunction& d, uint32_t allowed)
{
  const FunctionDecl* f = d.f;
  return !d.templated && !f->isTemplate && f->templateParams.empty() && plainShape(f, allowed);
}

// A member function that no name finds, or that an expression finds by what it does: a constructor, a destructor, a conversion,
// an operator. What chooses one goes through its class's member list (GlobalScope::Impl::membersRead).
static bool isSpecialMember(const FunctionDecl* f)
{
  return (f->flags & (DF_Constructor | DF_Destructor | DF_Conversion)) || (!f->name.empty() && f->name.last().special);
}

// One defined in its class, a template too, which is followed as a data member is, by that list (incrementalBuild). (Until 2026-12-30 one
// added, taken out or given another signature was a build from scratch: specs kpp/server_constructor_added_and_changed_is_incremental,
// kpp/server_operator_added_and_changed_is_incremental; until 2026-12-30 a constexpr one or a template was.)
bool plainSpecialMember(const DeclaredFunction& d)
{
  const FunctionDecl* f = d.f;
  const bool isTemplate = f->isTemplate || !f->templateParams.empty();
  if (!isSpecialMember(f) || !plainContainer(d.container) || inClassTemplate(d.container) || f->parent != d.container || f->name.parts.size() > 1 ||
      !f->objectArgs.empty() || (isTemplate ? !f->body || f->templateParams.empty() : !f->body && !(f->flags & (DF_Default | DF_Delete))))
    return false;
  constexpr uint32_t excluded = DF_Virtual | DF_Override | DF_Pure | DF_Final | DF_Friend | DF_Static | DF_Specialization | DF_ExternC;
  return !(f->flags & excluded);
}

bool plainFunctionTemplate(const DeclaredFunction& d)
{
  const FunctionDecl* f = d.f;
  const bool member = d.container && d.container->kind != NodeKind::NamespaceDecl;
  return (!member || (plainContainer(d.container) && !inClassTemplate(d.container) && f->parent == d.container)) && !f->templateParams.empty() &&
         f->name.parts.size() == 1 && !f->name.last().hasTemplateArgs && f->body && plainShape(f, 0);
}

bool plainOverride(const DeclaredFunction& d)
{
  const FunctionDecl* f = d.f;
  if (f->overrideCondition || (f->flags & (DF_Pure | DF_Final | DF_Destructor | DF_Static)))
    return false;
  // A definition outside its class (`i32 Mid::value() const { ... }`) has its declaration's `virtual` once attached (an added
  // one has none yet: it is a plain function): one taken out goes as a plain function's does, and as an override taken out
  // (incrementalBuild: its declaration overrides, or the build is one from scratch).
  if (f->name.parts.size() > 1 && (!d.container || d.container->kind != NodeKind::ClassDecl))
    return (f->flags & DF_Virtual) && !(f->flags & DF_Override) && plainFunction(d, DF_Virtual);
  if (!(f->flags & (DF_Override | DF_Virtual)) || !d.container || d.container->kind != NodeKind::ClassDecl ||
      f->parent != d.container || f->name.parts.size() != 1)
    return false;
  return plainContainer(d.container) && plainFunction(d, DF_Virtual | DF_Override);
}

void collectClasses(Span<Decl*> decls, Decl* container, bool inTemplate, const std::vector<Token>& tokens, std::vector<DeclaredClass>& out)
{
  const bool nested = container && container->kind == NodeKind::ClassDecl;
  for (Decl* d : decls)
  {
    if (d && d->kind == NodeKind::NamespaceDecl)
      collectClasses(static_cast<NamespaceDecl*>(d)->decls, d, inTemplate, tokens, out);
    if (!d || d->kind != NodeKind::ClassDecl || !static_cast<ClassDecl*>(d)->isDefinition)
      continue;
    auto* c = static_cast<ClassDecl*>(d);
    // (in a class not one that a data member's type defines, `struct { i32 a; } inner;`, which is that member's, nor what the parser makes of a
    // `union enum`, at its first token)
    if (nested && (c->name.parts.size() != 1 || c->lambda || c->isClosure || (c->flags & DF_Friend) || c->number != UINT32_MAX ||
                   c->token == container->token || c->endToken >= tokens.size() || !tokens[c->endToken].is(P::Semi)))
      continue;
    out.push_back({c, container, inTemplate});
    collectClasses(c->members, c, inTemplate || c->isTemplate || !c->templateParams.empty(), tokens, out);
  }
}

void collectEnums(Span<Decl*> decls, Decl* container, bool inTemplate, std::vector<DeclaredEnum>& out)
{
  for (Decl* d : decls)
    if (d && d->kind == NodeKind::NamespaceDecl)
      collectEnums(static_cast<NamespaceDecl*>(d)->decls, d, inTemplate, out);
    else if (d && d->kind == NodeKind::ClassDecl)
      collectEnums(static_cast<ClassDecl*>(d)->members, d, inTemplate || d->isTemplate || !d->templateParams.empty(), out);
    // (not the enumeration of a `union enum`'s tags, which the parser declares in it at its first token)
    else if (d && d->kind == NodeKind::EnumDecl && static_cast<EnumDecl*>(d)->isDefinition &&
             !(container && container->kind == NodeKind::ClassDecl && static_cast<ClassDecl*>(container)->isTypedUnion && d->token == container->token))
      out.push_back({static_cast<EnumDecl*>(d), container, inTemplate});
}

static bool wholeClass(const ClassDecl* c, const Decl* container, const std::vector<Token>& tokens);

// Whether what class c declares by m comes and goes with it (plainClass): nothing of it is told but by a whole index. (Until 2026-12-30 only a
// class of data members, plain functions, aliases and static_asserts was taken in, any other was built from scratch: spec
// kpp/server_class_put_in_and_taken_out_with_all_it_declares_is_incremental.)
static bool comesWithItsClass(const Decl* m, const ClassDecl* c, const std::vector<Token>& tokens)
{
  if (!m || m->when || (m->attributes & ATTR_Deprecated) || m->filePrivate || m->audience)
    return false;
  const bool templated = m->isTemplate || !m->templateParams.empty();
  switch (m->kind)
  {
    case NodeKind::FunctionDecl:
    {
      auto* f = static_cast<const FunctionDecl*>(m);
      if ((f->flags & (DF_Specialization | DF_ExternC)) || f->name.empty() || !f->objectArgs.empty())
        return false;
      if ((f->flags & DF_Friend) && !f->body)
        return true; // (it gives a function declared elsewhere its access: no name of its own)
      return f->name.parts.size() == 1 && (f->body || (!templated && (f->flags & (DF_Default | DF_Delete | DF_Pure))));
    }
    case NodeKind::VariableDecl:
      return !templated && !(m->flags & (DF_Typedef | DF_ExternC | DF_Extern | DF_ThreadLocal | DF_Friend | DF_Specialization)) &&
             static_cast<const VariableDecl*>(m)->name.parts.size() == 1;
    case NodeKind::UsingAliasDecl:
    case NodeKind::EmptyDecl:
      return true;
    case NodeKind::UsingNameDecl:
      return !static_cast<const UsingNameDecl*>(m)->isEnum; // (whose enumerators finishIndex puts in the class's scope)
    case NodeKind::StaticAssertDecl:
      return plainAside({const_cast<Decl*>(m), const_cast<ClassDecl*>(c), false});
    case NodeKind::EnumDecl:
      return wholeEnum({static_cast<EnumDecl*>(const_cast<Decl*>(m)), const_cast<ClassDecl*>(c), false}, tokens);
    case NodeKind::ClassDecl: // (`friend class X;` declares none)
      return (m->flags & DF_Friend) ? !static_cast<const ClassDecl*>(m)->isDefinition : wholeClass(static_cast<const ClassDecl*>(m), c, tokens);
    default:
      return false;
  }
}

static bool wholeClass(const ClassDecl* c, const Decl* container, const std::vector<Token>& tokens)
{
  if (!c->isDefinition || c->parent != container || c->name.parts.size() != 1 || c->name.last().special || c->name.last().hasTemplateArgs || c->isTemplate ||
      !c->templateParams.empty() || !c->instanceParams.empty() || c->keyword == Kw::union_ || c->isTypedUnion || c->isClosure || c->lambda ||
      c->filePrivate || c->audience || !c->flagBits.empty() || !c->absentMembers.empty() || c->when || c->builtin ||
      (c->flags & (DF_Friend | DF_ExternC | DF_Specialization)) || (c->attributes & (ATTR_Deprecated | ATTR_ForeignVtable)))
    return false;
  // (`class X { ... };` alone: no declarator after it, `struct { ... } x;`, which declares an object too)
  if (c->endToken >= tokens.size() || !tokens[c->endToken].is(P::Semi))
    return false;
  return std::all_of(c->members.begin(), c->members.end(), [&](const Decl* m) { return comesWithItsClass(m, c, tokens); });
}

bool plainClass(const DeclaredClass& d, const std::vector<Token>& tokens)
{
  return !d.templated && (!d.container || d.container->kind == NodeKind::NamespaceDecl || plainContainer(d.container)) && wholeClass(d.c, d.container, tokens);
}

// The name by which a lookup finds a type that m declares or brings into its class: a nested class's or enumeration's, an alias's, a
// using-declaration's; UINT32_MAX: none.
static uint32_t typeNameOf(const Decl* m)
{
  if (m->kind == NodeKind::UsingAliasDecl)
    return static_cast<const UsingAliasDecl*>(m)->name;
  if ((m->kind != NodeKind::ClassDecl || (m->flags & DF_Friend)) && m->kind != NodeKind::EnumDecl && m->kind != NodeKind::UsingNameDecl)
    return UINT32_MAX;
  const QualifiedName& name = m->kind == NodeKind::ClassDecl  ? static_cast<const ClassDecl*>(m)->name
                              : m->kind == NodeKind::EnumDecl ? static_cast<const EnumDecl*>(m)->name
                                                              : static_cast<const UsingNameDecl*>(m)->name;
  return name.empty() ? UINT32_MAX : name.last().symbol;
}

// One past an enumeration's last token, its `;` included: an explicit type's declaration ends past it (Parser::parseExplicitType).
static uint32_t enumEnd(const EnumDecl* e, const std::vector<Token>& tokens)
{
  return !e->isExplicitType && e->endToken < tokens.size() && tokens[e->endToken].is(P::Semi) ? e->endToken + 1 : e->endToken;
}

bool wholeEnum(const DeclaredEnum& d, const std::vector<Token>& tokens)
{
  const EnumDecl* e = d.e;
  if (d.templated || (!e->isKpp && !e->isExplicitType) || !e->isClass || e->parent != d.container || e->name.parts.size() != 1 || e->name.last().special ||
      e->name.last().hasTemplateArgs || e->isTemplate || !e->templateParams.empty() || e->number != UINT32_MAX || e->when || e->filePrivate || e->audience ||
      e->builtin || (e->flags & (DF_Friend | DF_ExternC | DF_Specialization)) || (e->attributes & (ATTR_Deprecated | ATTR_C)) ||
      (d.container && d.container->kind != NodeKind::NamespaceDecl && !plainContainer(d.container)))
    return false;
  // (`enum class X { ... };` alone: no declarator after it, which declares an object too)
  if (!e->isExplicitType && (e->endToken >= tokens.size() || !tokens[e->endToken].is(P::Semi)))
    return false;
  for (const Decl* en : e->enumerators)
    if (!en || en->kind != NodeKind::EnumeratorDecl || en->when)
      return false;
  for (const Decl* m : e->members)
  {
    if (!m || m->when || (m->attributes & ATTR_Deprecated) || m->filePrivate || m->audience)
      return false;
    if (m->builtin || m->kind == NodeKind::UsingAliasDecl || m->kind == NodeKind::EmptyDecl)
      continue;
    if (m->kind != NodeKind::FunctionDecl)
      return false;
    auto* f = static_cast<const FunctionDecl*>(m);
    if ((f->flags & (DF_Friend | DF_Specialization | DF_ExternC)) || f->name.parts.size() != 1 || !f->objectArgs.empty() ||
        (!f->body && !(f->flags & (DF_Default | DF_Delete))))
      return false;
  }
  return true;
}

void alignToDeclarations(const std::vector<Token>& a, std::string_view ta, const std::vector<Token>& b, std::string_view tb,
                         const std::vector<bool>& boundsA, const std::vector<bool>& boundsB, std::vector<uint32_t>& map)
{
  const uint32_t none = UINT32_MAX;
  const size_t n = map.size();
  std::vector<bool> reached(b.size(), false); // (the new tokens an old one is kept at, as the slides leave them)
  for (uint32_t m : map)
    if (m != none)
      reached[m] = true;
  // A run's places scored: one that meets another run (the two are then one, a member added with the `}` the diff took for its
  // class's: a friend function's) above all, then by how many of its two ends are declaration bounds; on a tie the diff's own
  // place, then the nearest. A place's neighbours outside the tokens the slide moves are as they are now: the one before a run
  // slid left, the one after a run slid right.
  struct Place
  {
    ptrdiff_t shift = 0;
    int score = -1;
  };
  auto bestPlace = [&](const std::vector<bool>& bounds, size_t s, size_t e, size_t left, size_t right, auto&& apart)
  {
    auto score = [&](ptrdiff_t k)
    {
      size_t from = size_t(ptrdiff_t(s) + k), to = size_t(ptrdiff_t(e) + k);
      bool meets = (k <= 0 && from > 0 && apart(from - 1)) || (k >= 0 && apart(to));
      return 3 * int(meets) + int(from < bounds.size() && bounds[from]) + int(to < bounds.size() && bounds[to]);
    };
    Place best{0, score(0)};
    for (size_t k = 1; k <= std::max(left, right); ++k)
      for (ptrdiff_t shift : {-ptrdiff_t(k), ptrdiff_t(k)})
        if ((shift < 0 ? k <= left : k <= right))
          if (int sc = score(shift); sc > best.score)
            best = {shift, sc};
    return best.shift;
  };
  for (size_t o = 0; o + 1 < n; ++o)
  {
    if (map[o] == none)
      continue;
    if (map[o + 1] != none && map[o + 1] > map[o] + 1)
    {
      // Added: the new tokens [s, e) between old o and o + 1, which are kept side by side. It slides left by k while each of
      // the k old tokens before it is kept at the new token before it and that token is the one at the run's end (the old one
      // then takes that place), right while each of the k after it is kept at the token after it and that token is the one at
      // the run's start.
      const size_t s = map[o] + 1, e = map[o + 1];
      size_t left = 0, right = 0;
      while (left + 1 <= o + 1 && left + 1 <= s && map[o - left] == s - left - 1 && sameToken(b[s - left - 1], tb, b[e - left - 1], tb))
        ++left;
      while (o + 1 + right < n && e + right < b.size() && map[o + 1 + right] == e + right && sameToken(b[s + right], tb, b[e + right], tb))
        ++right;
      ptrdiff_t shift = bestPlace(boundsB, s, e, left, right, [&](size_t k) { return k < b.size() && !reached[k]; });
      for (ptrdiff_t k = 1; k <= -shift; ++k)
      {
        map[o + 1 - size_t(k)] = uint32_t(e - size_t(k));
        reached[s - size_t(k)] = false;
      }
      for (ptrdiff_t k = 1; k <= -shift; ++k)
        reached[e - size_t(k)] = true;
      for (ptrdiff_t k = 0; k < shift; ++k)
      {
        map[o + 1 + size_t(k)] = uint32_t(s + size_t(k));
        reached[e + size_t(k)] = false;
      }
      for (ptrdiff_t k = 0; k < shift; ++k)
        reached[s + size_t(k)] = true;
      o += size_t(std::max<ptrdiff_t>(shift, 0)); // (past the old tokens it moved, next to the run's new place)
      continue;
    }
    if (map[o + 1] != none)
      continue;
    // Removed: the old tokens [s, e) between o and d, which are kept side by side (else a replacement, left as it is). It slides
    // left while each old token before it is kept at the place before the last and is the token at the run's end (that one then
    // takes the place), right while each after it is kept at the next place and is the token at the run's start.
    size_t d = o + 1;
    while (d < n && map[d] == none)
      ++d;
    if (d >= n || map[d] != map[o] + 1)
    {
      o = d - 1;
      continue;
    }
    const size_t s = o + 1, e = d;
    size_t left = 0, right = 0;
    while (left + 1 <= s && map[s - left - 1] == map[o] - left && (left == 0 || map[s - left - 1] != none) && sameToken(a[s - left - 1], ta, a[e - left - 1], ta))
      ++left;
    while (e + right < n && map[e + right] == map[d] + right && sameToken(a[s + right], ta, a[e + right], ta))
      ++right;
    ptrdiff_t shift = bestPlace(boundsA, s, e, left, right, [&](size_t k) { return k < n && map[k] == none; });
    for (ptrdiff_t k = 1; k <= -shift; ++k)
    {
      map[e - size_t(k)] = map[s - size_t(k)];
      map[s - size_t(k)] = none;
    }
    for (ptrdiff_t k = 0; k < shift; ++k)
    {
      map[s + size_t(k)] = map[e + size_t(k)];
      map[e + size_t(k)] = none;
    }
    o = e + size_t(std::max<ptrdiff_t>(shift, 0)) - 1;
  }
}

// An enumeration whose enumerators an edit may change, kept whole (graftFunctions takes the changed ones out and puts the new
// ones in): an enum class of kpp source in a namespace (or at the top level), not a template's, an explicit type, private to its
// file, under a `when` or local, each enumerator written as one (no macro's).
bool plainEnum(const EnumDecl* e)
{
  if (!e->isKpp || !e->isClass || !e->isDefinition || e->isExplicitType || (e->parent && e->parent->kind != NodeKind::NamespaceDecl) ||
      e->name.parts.size() != 1 || e->name.last().hasTemplateArgs || e->isTemplate || !e->templateParams.empty() || e->number != UINT32_MAX ||
      e->when || e->filePrivate || e->audience || e->builtin || (e->flags & (DF_Friend | DF_ExternC | DF_Specialization)) || e->enumerators.empty())
    return false;
  for (const Decl* d : e->enumerators)
    if (!d || d->kind != NodeKind::EnumeratorDecl || d->when)
      return false;
  return true;
}

// An enumerator's tokens: its attributes, its name and its value, to the `,`, `}` or `;` after them (one past its last).
std::pair<uint32_t, uint32_t> enumeratorSpan(const EnumeratorDecl* en, const std::vector<Token>& tokens)
{
  uint32_t k = en->token + 1;
  for (int depth = 0; k < tokens.size(); ++k)
    if (tokens[k].is(P::LParen) || tokens[k].is(P::LBracket) || tokens[k].is(P::LBrace))
      ++depth;
    else if (tokens[k].is(P::RParen) || tokens[k].is(P::RBracket) || tokens[k].is(P::RBrace))
    {
      if (depth == 0)
        break;
      --depth;
    }
    else if (depth == 0 && (tokens[k].is(P::Comma) || tokens[k].is(P::Semi)))
      break;
  return {withAttributes(tokens, en->token), k};
}

// A namespace's, a class's or an enumeration's end (its `}`, and a class's `;`) that the diff kept at another place, or at none,
// where its head (its first token to its `{`) is kept at a new container's of its kind: kept at that container's end instead,
// where the places stay in order. An old token the diff kept there (a function's `}`) then has none. A function added at a
// namespace's end, beside functions added after the namespace, has a `}` of its own beside the namespace's, and the diff kept the
// namespace's at the last added function's (one run added between the two, the new namespace's `}` in it); taken out again, the
// namespace's `}` was one of the run taken out, and the last function's kept at the namespace's. Until 2026-12-15 either left a
// `}` with no place: "a change outside whole functions", a build from scratch.
void keepContainerEnds(const std::vector<Token>& a, const std::vector<Token>& b, const std::vector<Decl*>& oldContainers,
                       const std::vector<Decl*>& newContainers, std::vector<uint32_t>& map)
{
  const uint32_t none = UINT32_MAX;
  struct Braces
  {
    uint32_t open = UINT32_MAX, close = UINT32_MAX, end = UINT32_MAX; // its `{`, its `}`, one past its end (a class's `;`)
  };
  auto bracesOf = [](const Decl* c, const std::vector<Token>& tokens)
  {
    Braces braces;
    if (c->endToken == 0 || c->endToken > tokens.size() || !tokens[c->endToken - 1].is(P::RBrace))
      return braces;
    int depth = 0;
    for (uint32_t k = c->token; k + 1 < c->endToken && braces.open == UINT32_MAX; ++k)
      if (tokens[k].is(P::LParen) || tokens[k].is(P::LBracket))
        ++depth;
      else if (tokens[k].is(P::RParen) || tokens[k].is(P::RBracket))
        --depth;
      else if (depth == 0 && tokens[k].is(P::LBrace))
        braces.open = k;
    if (braces.open == UINT32_MAX)
      return braces;
    braces.close = c->endToken - 1;
    braces.end = c->endToken < tokens.size() && tokens[c->endToken].is(P::Semi) ? c->endToken + 1 : c->endToken;
    return braces;
  };
  auto kept = [](const Decl* c)
  {
    return c->kind == NodeKind::NamespaceDecl || c->kind == NodeKind::ClassDecl || c->kind == NodeKind::EnumDecl;
  };
  std::unordered_map<uint32_t, const Decl*> newAt; // a new container's first token -> it
  for (const Decl* c : newContainers)
    if (kept(c))
      newAt[c->token] = c;
  std::vector<uint32_t> from(b.size(), none); // a new token -> the old token kept there
  for (uint32_t k = 0; k < map.size(); ++k)
    if (map[k] != none)
      from[map[k]] = k;
  // (the inner ones first: an outer container's end then has the inner one's at its place before it)
  for (auto c = oldContainers.rbegin(); c != oldContainers.rend(); ++c)
  {
    if (!kept(*c) || (*c)->token >= map.size() || map[(*c)->token] == none)
      continue;
    auto it = newAt.find(map[(*c)->token]);
    if (it == newAt.end() || it->second->kind != (*c)->kind)
      continue;
    Braces was = bracesOf(*c, a), now = bracesOf(it->second, b);
    if (was.open == none || now.open == none || was.end > map.size() || was.open - (*c)->token != now.open - it->second->token ||
        was.end - was.close != now.end - now.close)
      continue;
    bool head = true, there = true;
    for (uint32_t k = (*c)->token; head && k <= was.open; ++k)
      head = map[k] == map[(*c)->token] + (k - (*c)->token);
    for (uint32_t k = 0; k < was.end - was.close; ++k)
      there = there && map[was.close + k] == now.close + k;
    if (!head || there)
      continue;
    std::vector<std::pair<uint32_t, uint32_t>> taken; // (an old token kept at the new end, its place)
    for (uint32_t k = 0; k < was.end - was.close; ++k)
      if (uint32_t s = from[now.close + k]; s != none && s != was.close + k)
      {
        taken.push_back({s, map[s]});
        map[s] = none;
      }
    uint32_t before = was.close, after = was.end;
    while (before > 0 && map[before - 1] == none)
      --before;
    while (after < map.size() && map[after] == none)
      ++after;
    if ((before > 0 && map[before - 1] >= now.close) || (after < map.size() && map[after] < now.end))
    {
      for (auto [s, place] : taken)
        map[s] = place;
      continue;
    }
    for (uint32_t k = 0; k < was.end - was.close; ++k)
    {
      if (map[was.close + k] != none)
        from[map[was.close + k]] = none;
      map[was.close + k] = now.close + k;
      from[now.close + k] = was.close + k;
    }
  }
}

// (an enumeration that only a whole index takes: wholeEnum)
static constexpr const char* wholeEnumRefused =
  "an enumeration changed (its underlying type, an enumerator or a member), was added or taken out: one that is no enum class, a template's, "
  "one private to its file, under a `when` or deprecated, or with a friend";

bool functionsOnly(Build& kept, size_t i, std::string text, FunctionChange& out, std::string& why)
{
  const ParsedFile& old = *kept.parsed[i];
  const std::vector<Token>& oldTokens = kept.lexed[i].tokens;
  std::string_view oldText = kept.files[i].text;
  if (!old.diagnostics.empty() || kept.files[i].path.extension() != ".kpp")
    return why = "parse errors, or not a .kpp file", false;
  out.index = i;
  out.text = std::move(text);
  out.lexed = lex(out.text, *kept.symbols);
  out.tokens = out.lexed.tokens;
  out.parsed = std::make_unique<ParsedFile>();
  out.parsed->path = old.path;
  out.parsed->index = old.index;
  out.parsed->lambdaTag = old.lambdaTag;
  out.parsed->package = old.package;
  out.parsed->packageRoot = old.packageRoot;
  out.parsed->audience = old.audience;
  out.parsed->isLibrary = old.isLibrary;
  out.parsed->thisReference = old.thisReference;
  out.parsed->library = old.library;
  out.parsed->libraryScope = old.libraryScope;
  parseFile(out.tokens, out.text, *kept.symbols, *out.parsed, dialectOfPath(out.parsed->path), &kept.options.configValues);
  if (!out.parsed->diagnostics.empty() || out.lexed.errorCount)
    return why = "the new text has errors", false;
  if (!sameAudienceLists(old, *out.parsed))
    return why = listsChanged, false;
  if (old.declarationConditions.size() != out.parsed->declarationConditions.size())
    return why = conditionsChanged, false;
  if ((old.droppedWhen || out.parsed->droppedWhen) && !sameDropped(old, oldTokens, oldText, *out.parsed, out.tokens, out.text))
    return why = "a false when's dropped declarations changed (their names are kept in the index)", false;
  std::vector<DeclaredFunction> oldFunctions, newFunctions;
  std::vector<Decl*> oldContainers, newContainers;
  std::vector<DeclaredMember> oldMembers, newMembers;
  collectFunctions(old.decls, nullptr, false, oldFunctions, oldContainers, &oldMembers);
  collectFunctions(out.parsed->decls, nullptr, false, newFunctions, newContainers, &newMembers);
  std::vector<DeclaredAside> oldAside, newAside;
  collectAside(old.decls, nullptr, false, oldAside);
  collectAside(out.parsed->decls, nullptr, false, newAside);
  if (!tokenMap(oldTokens, oldText, out.tokens, out.text, out.map))
    return why = "the two versions differ too much to pair their tokens", false;
  // (a declaration's bounds in each version: its first token, its attributes included, and the token after its last, its `;`
  // included, where the diff's runs are slid to)
  auto boundsOf = [](const std::vector<Token>& tokens, const std::vector<DeclaredFunction>& functions, const std::vector<Decl*>& containers,
                     const std::vector<DeclaredMember>& members, const std::vector<DeclaredAside>& aside)
  {
    std::vector<bool> bounds(tokens.size() + 1, false);
    auto mark = [&](uint32_t start, uint32_t end)
    {
      if (start < bounds.size())
        bounds[start] = true;
      if (end < bounds.size())
        bounds[end] = true;
    };
    for (const DeclaredFunction& d : functions)
      mark(declarationStart(tokens, d.f), d.f->endToken);
    for (const DeclaredMember& d : members)
      mark(withAttributes(tokens, d.v->token), memberEnd(d.v, tokens));
    for (const DeclaredAside& d : aside)
      mark(withAttributes(tokens, d.d->token), d.d->endToken);
    for (const Decl* c : containers)
      mark(withAttributes(tokens, c->token), c->endToken < tokens.size() && tokens[c->endToken].is(P::Semi) ? c->endToken + 1 : c->endToken);
    return bounds;
  };
  alignToDeclarations(oldTokens, oldText, out.tokens, out.text, boundsOf(oldTokens, oldFunctions, oldContainers, oldMembers, oldAside),
                      boundsOf(out.tokens, newFunctions, newContainers, newMembers, newAside), out.map);
  keepContainerEnds(oldTokens, out.tokens, oldContainers, newContainers, out.map);
  std::vector<bool> oldCovered(oldTokens.size(), false), newCovered(out.tokens.size(), false);
  // Classes added or removed whole (plainClass): a fixture test's, which the parser declares beside the test's function
  // (parseTest), or one written. A kept class is one whose head (its first token, its attributes included, to its `{`)
  // and whose end (its `}` to its `;`) have places, side by side, at a new class's: its members are paired below, as any kept
  // class's are. The others are taken out, the new ones not paired put in, each with all of its tokens, and their members with
  // them, not on their own. A class in a class is kept beside the new one's in the class that its own is kept as. (Until 2026-12-30
  // one put in, taken out or given another head in a class that stays was a build from scratch, "a change outside whole functions and
  // data members": spec kpp/server_class_in_a_class_put_in_and_taken_out_is_incremental.)
  std::vector<DeclaredClass> oldClasses, newClasses;
  collectClasses(old.decls, nullptr, false, oldTokens, oldClasses);
  collectClasses(out.parsed->decls, nullptr, false, out.tokens, newClasses);
  struct ClassSpan
  {
    uint32_t start = 0, open = UINT32_MAX, close = UINT32_MAX, end = 0; // its first token, its `{`, its `}`, one past its `;`
  };
  auto spanOf = [](const ClassDecl* c, const std::vector<Token>& tokens)
  {
    ClassSpan span;
    span.start = withAttributes(tokens, c->token);
    span.end = c->endToken < tokens.size() && tokens[c->endToken].is(P::Semi) ? c->endToken + 1 : c->endToken;
    int depth = 0;
    for (uint32_t k = c->token; k < c->endToken && k < tokens.size(); ++k)
      if (tokens[k].is(P::LParen) || tokens[k].is(P::LBracket))
        ++depth;
      else if (tokens[k].is(P::RParen) || tokens[k].is(P::RBracket))
        --depth;
      else if (depth == 0 && tokens[k].is(P::LBrace))
      {
        span.open = k;
        break;
      }
    int braces = 0;
    for (uint32_t k = span.open; k < c->endToken && k < tokens.size(); ++k)
      if (tokens[k].is(P::LBrace))
        ++braces;
      else if (tokens[k].is(P::RBrace) && --braces == 0)
      {
        span.close = k;
        break;
      }
    return span;
  };
  auto contiguous = [&](uint32_t from, uint32_t to)
  {
    bool same = from < to && to <= out.map.size() && out.map[from] != UINT32_MAX;
    for (uint32_t k = from; same && k < to; ++k)
      same = out.map[k] == out.map[from] + (k - from);
    return same;
  };
  // Namespaces, a block at a time: one is kept where its head (its first token, its attributes included, to its `{`) and its `}` have the
  // places of a new one's, and the block it is in is kept as the new one's. Any other is taken out, and a new one that none is kept as is
  // put in: no token of theirs has a place in the other version, so that what they declare goes and comes with them. (Until 2026-12-30
  // one put in, taken out or renamed was a build from scratch, "a change outside whole functions and data members": specs
  // kpp/server_namespace_put_in_renamed_and_taken_out_is_incremental, kpp/server_source_file_added_renamed_and_taken_out_is_incremental.)
  {
    struct Block
    {
      NamespaceDecl* ns;
      NamespaceDecl* container;
      uint32_t start, open, close; // its first token, its `{`, its `}`
    };
    auto blocksOf = [](Span<Decl*> declared, const std::vector<Token>& tokens)
    {
      std::vector<Block> blocks;
      auto collect = [&](auto& self, Span<Decl*> decls, NamespaceDecl* container) -> void
      {
        for (Decl* d : decls)
        {
          if (!d || d->kind != NodeKind::NamespaceDecl || d->endToken == 0 || d->endToken > tokens.size())
            continue;
          auto* ns = static_cast<NamespaceDecl*>(d);
          uint32_t open = ns->token;
          while (open + 1 < ns->endToken && !tokens[open].is(P::LBrace))
            ++open;
          blocks.push_back({ns, container, withAttributes(tokens, ns->token), open, ns->endToken - 1});
          self(self, ns->decls, ns);
        }
      };
      collect(collect, declared, nullptr);
      return blocks;
    };
    const std::vector<Block> was = blocksOf(old.decls, oldTokens), now = blocksOf(out.parsed->decls, out.tokens);
    auto whole = [&](const Block& b) // (whether it can come or go: a file's declarations of a scoped library are in the library's namespace)
    {
      if (b.ns->name == UINT32_MAX || b.ns->isInline || b.ns->when)
        why = "an added, removed or renamed namespace is an unnamed or an inline one, or under a `when`";
      else if (!b.container && out.parsed->libraryScope != UINT32_MAX)
        why = "an added, removed or renamed namespace is a top-level one of a scoped library";
      else
        return true;
      return false;
    };
    std::unordered_map<uint32_t, const Block*> newAt; // a new block's first token -> it
    for (const Block& b : now)
      newAt[b.start] = &b;
    std::unordered_map<const NamespaceDecl*, const NamespaceDecl*> keptAs; // a kept block -> the new one it is kept as
    std::unordered_map<const NamespaceDecl*, NamespaceDecl*> keptOf;       // and back
    for (const Block& b : was)
    {
      auto it = contiguous(b.start, b.open + 1) ? newAt.find(out.map[b.start]) : newAt.end();
      const Block* n = it == newAt.end() ? nullptr : it->second;
      auto around = b.container ? keptAs.find(b.container) : keptAs.end();
      if (n && n->open - n->start == b.open - b.start && out.map[b.close] == n->close &&
          (b.container ? around != keptAs.end() && around->second == n->container : !n->container))
      {
        keptAs[b.ns] = n->ns;
        keptOf[n->ns] = b.ns;
        continue;
      }
      if (!whole(b))
        return false;
      out.removedNamespaces.push_back({b.ns, b.container});
      for (uint32_t k = b.start; k <= b.close; ++k)
      {
        out.map[k] = UINT32_MAX;
        if (k <= b.open || k == b.close)
          oldCovered[k] = true;
      }
    }
    std::vector<bool> inNew(out.tokens.size(), false);
    for (const Block& b : now)
    {
      if (keptOf.count(b.ns))
        continue;
      if (!whole(b))
        return false;
      auto around = b.container ? keptOf.find(b.container) : keptOf.end();
      out.addedNamespaces.push_back({b.ns, around != keptOf.end() ? around->second : b.container});
      for (uint32_t k = b.start; k <= b.close; ++k)
      {
        inNew[k] = true;
        if (k <= b.open || k == b.close)
          newCovered[k] = true;
      }
    }
    if (!out.addedNamespaces.empty())
      for (uint32_t& place : out.map)
        if (place != UINT32_MAX && inNew[place])
          place = UINT32_MAX;
  }
  std::unordered_map<uint32_t, std::pair<const DeclaredClass*, ClassSpan>> newClassAt; // a new class's first token -> it
  for (const DeclaredClass& d : newClasses)
    newClassAt[withAttributes(out.tokens, d.c->token)] = {&d, spanOf(d.c, out.tokens)};
  std::unordered_set<const Decl*> pairedNewClasses;
  std::unordered_map<const Decl*, const Decl*> keptClassAs; // a kept class -> the new one it is kept as
  std::vector<const DeclaredClass*> removedClasses, addedClasses;
  auto isClass = [](const Decl* d) { return d && d->kind == NodeKind::ClassDecl; };
  for (const DeclaredClass& d : oldClasses)
  {
    auto around = isClass(d.container) ? keptClassAs.find(d.container) : keptClassAs.end();
    if (isClass(d.container) && around == keptClassAs.end())
      continue; // (it goes with the class it is in)
    ClassSpan span = spanOf(d.c, oldTokens);
    if (span.open != UINT32_MAX && span.close != UINT32_MAX && contiguous(span.start, span.open + 1) && contiguous(span.close, span.end))
      if (auto it = newClassAt.find(out.map[span.start]); it != newClassAt.end())
      {
        const Decl* holder = it->second.first->container;
        const ClassSpan& now = it->second.second;
        if ((around != keptClassAs.end() ? holder == around->second : !isClass(holder)) && now.open != UINT32_MAX && now.close != UINT32_MAX &&
            now.open - now.start == span.open - span.start && now.end - now.close == span.end - span.close && out.map[span.close] == now.close)
        {
          pairedNewClasses.insert(it->second.first->c);
          keptClassAs[d.c] = it->second.first->c;
          continue;
        }
      }
    removedClasses.push_back(&d);
    for (uint32_t k = span.start; k < span.end && k < oldCovered.size(); ++k)
      oldCovered[k] = true;
  }
  for (const DeclaredClass& d : newClasses)
    if (!pairedNewClasses.count(d.c) && (!isClass(d.container) || pairedNewClasses.count(d.container)))
    {
      addedClasses.push_back(&d);
      ClassSpan span = spanOf(d.c, out.tokens);
      for (uint32_t k = span.start; k < span.end && k < newCovered.size(); ++k)
        newCovered[k] = true;
    }
  for (const DeclaredClass* d : removedClasses)
    if (!plainClass(*d, oldTokens))
      return why = "a removed or changed class that only a whole index takes (a template, a union, one with a nested template or union, an "
                   "anonymous class, a `using enum`, a deprecated member, a member defined elsewhere)",
             false;
  for (const DeclaredClass* d : addedClasses)
    if (!plainClass(*d, out.tokens))
      return why = "an added or changed class that only a whole index takes (a template, a union, one with a nested template or union, an "
                   "anonymous class, a `using enum`, a deprecated member, a member defined elsewhere)",
             false;
  // (what they and the types in them declare comes and goes with them)
  std::unordered_set<const Decl*> wholeClasses;
  for (const auto* list : {&removedClasses, &addedClasses})
    for (const DeclaredClass* d : *list)
    {
      wholeClasses.insert(d->c);
      forEachMember(d->c, [&](const Decl* m)
      {
        if (m->kind == NodeKind::ClassDecl || m->kind == NodeKind::EnumDecl)
          wholeClasses.insert(m);
      });
    }
  std::erase_if(oldContainers, [&](const Decl* c) { return wholeClasses.count(c) != 0; });
  std::erase_if(newContainers, [&](const Decl* c) { return wholeClasses.count(c) != 0; });
  std::erase_if(oldFunctions, [&](const DeclaredFunction& d) { return wholeClasses.count(d.container) != 0; });
  std::erase_if(newFunctions, [&](const DeclaredFunction& d) { return wholeClasses.count(d.container) != 0; });
  std::erase_if(oldMembers, [&](const DeclaredMember& d) { return wholeClasses.count(d.container) != 0; });
  std::erase_if(newMembers, [&](const DeclaredMember& d) { return wholeClasses.count(d.container) != 0; });
  std::erase_if(oldAside, [&](const DeclaredAside& d) { return wholeClasses.count(d.container) != 0; });
  std::erase_if(newAside, [&](const DeclaredAside& d) { return wholeClasses.count(d.container) != 0; });
  // Enumerations whose enumerators the edit changed (plainEnum, with its head, to its `{`, and its `}` kept at a new one's): kept
  // whole. Its enumerators are kept as far as each is at a new one's place, side by side, with its name and value, so that
  // each value is as it was; those after are taken out and the new ones after them put in (graftFunctions). The members the
  // parser generates (str(), fromStr(), isValid() ...: Decl::builtin), which span the enumeration from its first token to its
  // `}`, are kept with it: they are made of the enumerators, and what reads them is walked again (incrementalBuild). (Until
  // 2026-12-15 an enumerator added, taken out or given another value took the generated members out and added them, "an
  // enumeration changed", a build from scratch.)
  std::unordered_map<const Decl*, const Decl*> keptEnums; // an old enumeration -> the new one it is kept as
  {
    auto braceOf = [](const Decl* d, const std::vector<Token>& tokens)
    {
      for (uint32_t k = d->token; k < d->endToken && k < tokens.size(); ++k)
        if (tokens[k].is(P::LBrace))
          return k;
      return UINT32_MAX;
    };
    std::unordered_map<uint32_t, EnumDecl*> newEnumAt; // a new enumeration's first token -> it
    for (Decl* c : newContainers)
      if (c->kind == NodeKind::EnumDecl)
        newEnumAt[c->token] = static_cast<EnumDecl*>(c);
    for (Decl* c : oldContainers)
    {
      if (c->kind != NodeKind::EnumDecl || c->token >= out.map.size() || out.map[c->token] == UINT32_MAX)
        continue;
      auto it = newEnumAt.find(out.map[c->token]);
      auto* e = static_cast<EnumDecl*>(c);
      if (it == newEnumAt.end() || !plainEnum(e) || !plainEnum(it->second))
        continue;
      EnumDecl* now = it->second;
      uint32_t open = braceOf(e, oldTokens), newOpen = braceOf(now, out.tokens);
      if (open == UINT32_MAX || newOpen == UINT32_MAX || open - e->token != newOpen - now->token || !contiguous(e->token, open + 1) ||
          e->endToken == 0 || now->endToken == 0 || e->endToken > out.map.size() || out.map[e->endToken - 1] != now->endToken - 1)
        continue;
      std::vector<std::pair<uint32_t, uint32_t>> was, is;
      for (const Decl* d : e->enumerators)
        was.push_back(enumeratorSpan(static_cast<const EnumeratorDecl*>(d), oldTokens));
      for (const Decl* d : now->enumerators)
        is.push_back(enumeratorSpan(static_cast<const EnumeratorDecl*>(d), out.tokens));
      // (not one whose value names an enumerator after it, `A = C, B, C = 5`: kept, its value would stay as an edit of the
      // ones after it leaves it)
      auto namesLater = [](const EnumDecl* x, const std::vector<std::pair<uint32_t, uint32_t>>& spans, const std::vector<Token>& tokens)
      {
        std::unordered_map<uint32_t, size_t> at; // an enumerator's name -> its place
        for (size_t k = 0; k < x->enumerators.size(); ++k)
          at.emplace(static_cast<const EnumeratorDecl*>(x->enumerators[k])->name, k);
        for (size_t k = 0; k < spans.size(); ++k)
          for (uint32_t t = spans[k].first; t < spans[k].second && t < tokens.size(); ++t)
            if (tokens[t].getKind() == TokenKind::Identifier && t != x->enumerators[k]->token)
              if (auto it = at.find(tokens[t].id); it != at.end() && it->second >= k)
                return true;
        return false;
      };
      if (namesLater(e, was, oldTokens) || namesLater(now, is, out.tokens))
        continue;
      keptEnums[e] = now;
      size_t same = 0;
      while (same < was.size() && same < is.size() && was[same].second - was[same].first == is[same].second - is[same].first &&
             contiguous(was[same].first, was[same].second) && out.map[was[same].first] == is[same].first)
        ++same;
      // (the `,` after each, which the enumerators added or taken out leave or bring: `Red, Green` -> `Red, Green, Blue`)
      for (auto [from, to] : was)
        if (to < oldTokens.size() && oldTokens[to].is(P::Comma))
          oldCovered[to] = true;
      for (auto [from, to] : is)
        if (to < out.tokens.size() && out.tokens[to].is(P::Comma))
          newCovered[to] = true;
      if (same == was.size() && same == is.size())
        continue;
      FunctionChange::EnumEdit edit{e, same, {}, {}};
      for (size_t k = same; k < was.size(); ++k)
      {
        edit.removed.push_back(static_cast<EnumeratorDecl*>(e->enumerators[k]));
        for (uint32_t t = was[k].first; t < was[k].second; ++t)
          oldCovered[t] = true;
      }
      for (size_t k = same; k < is.size(); ++k)
      {
        edit.added.push_back(static_cast<EnumeratorDecl*>(now->enumerators[k]));
        for (uint32_t t = is[k].first; t < is[k].second; ++t)
          newCovered[t] = true;
      }
      out.enumEdits.push_back(std::move(edit));
    }
  }
  // The other enumerations and the explicit types (`using Checked = explicit bool;`): one is kept where all of its tokens have places
  // side by side, a new one's, or, but for its methods (paired below, as a class's are), its tokens to the end of its enumerators'
  // list and its end do. Any other is taken out, and a new one that none is kept as put in, whole (wholeEnum): with another
  // underlying type or other enumerators it is another type, what named it walked again. (Until 2026-12-30 one put in or taken
  // out, an explicit type too, was a build from scratch, and so was one of a class whose enumerators changed.)
  std::vector<DeclaredEnum> oldEnums, newEnums;
  collectEnums(old.decls, nullptr, false, oldEnums);
  collectEnums(out.parsed->decls, nullptr, false, newEnums);
  std::erase_if(oldEnums, [&](const DeclaredEnum& d) { return wholeClasses.count(d.e) != 0; });
  std::erase_if(newEnums, [&](const DeclaredEnum& d) { return wholeClasses.count(d.e) != 0; });
  std::unordered_set<const Decl*> keptNewEnums;
  for (auto [from, to] : keptEnums)
    keptNewEnums.insert(to);
  std::vector<const DeclaredEnum*> removedEnums, addedEnums;
  {
    std::unordered_map<uint32_t, EnumDecl*> newAt; // a new one's first token, its attributes included -> it
    for (const DeclaredEnum& d : newEnums)
      if (!keptNewEnums.count(d.e))
        newAt[withAttributes(out.tokens, d.e->token)] = d.e;
    auto braceOf = [](const EnumDecl* e, const std::vector<Token>& tokens)
    {
      uint32_t k = e->token;
      while (k < e->endToken && k < tokens.size() && !tokens[k].is(P::LBrace) && !tokens[k].is(P::Semi))
        ++k;
      return k < e->endToken && k < tokens.size() && tokens[k].is(P::LBrace) ? k : UINT32_MAX;
    };
    // One past its enumerators' list, whose `{` is at open: its own `}` included where methods follow it (`{ {A, B} i32 f() const; }`).
    // An explicit type has none (an explicit bool's two enumerators are at its head).
    auto listEnd = [](const EnumDecl* e, const std::vector<Token>& tokens, uint32_t open)
    {
      uint32_t k = open + 1;
      if (e->isExplicitType)
        return k;
      const bool braced = k < tokens.size() && tokens[k].is(P::LBrace);
      if (!e->enumerators.empty())
        k = enumeratorSpan(static_cast<const EnumeratorDecl*>(e->enumerators[e->enumerators.size() - 1]), tokens).second;
      else if (braced)
        ++k;
      if (k < tokens.size() && tokens[k].is(P::Comma))
        ++k;
      return braced && k < tokens.size() && tokens[k].is(P::RBrace) ? k + 1 : k;
    };
    auto keptAs = [&](const EnumDecl* e, const EnumDecl* now)
    {
      const uint32_t start = withAttributes(oldTokens, e->token), end = enumEnd(e, oldTokens);
      const uint32_t newStart = withAttributes(out.tokens, now->token), newEnd = enumEnd(now, out.tokens);
      if (e->isExplicitType != now->isExplicitType || e->token - start != now->token - newStart)
        return false;
      if (end - start == newEnd - newStart && contiguous(start, end))
        return true;
      const uint32_t open = braceOf(e, oldTokens), newOpen = braceOf(now, out.tokens);
      // (its last `}`, before its `;` where that is its declaration's)
      const uint32_t tail = e->isExplicitType ? 2 : 1 + (end - e->endToken), newTail = now->isExplicitType ? 2 : 1 + (newEnd - now->endToken);
      if (open == UINT32_MAX || newOpen == UINT32_MAX || e->enumerators.size() != now->enumerators.size() || tail != newTail ||
          !contiguous(end - tail, end) || out.map[end - tail] != newEnd - tail)
        return false;
      const uint32_t list = listEnd(e, oldTokens, open);
      return list - start == listEnd(now, out.tokens, newOpen) - newStart && contiguous(start, list);
    };
    for (const DeclaredEnum& d : oldEnums)
    {
      if (keptEnums.count(d.e))
        continue;
      const uint32_t start = withAttributes(oldTokens, d.e->token);
      auto it = out.map[start] == UINT32_MAX ? newAt.end() : newAt.find(out.map[start]);
      if (it != newAt.end() && !keptNewEnums.count(it->second) && keptAs(d.e, it->second))
      {
        keptEnums[d.e] = it->second;
        keptNewEnums.insert(it->second);
        continue;
      }
      removedEnums.push_back(&d);
      for (uint32_t k = start; k < enumEnd(d.e, oldTokens) && k < oldCovered.size(); ++k)
        oldCovered[k] = true;
    }
    for (const DeclaredEnum& d : newEnums)
      if (!keptNewEnums.count(d.e))
      {
        addedEnums.push_back(&d);
        for (uint32_t k = withAttributes(out.tokens, d.e->token); k < enumEnd(d.e, out.tokens) && k < newCovered.size(); ++k)
          newCovered[k] = true;
      }
  }
  std::unordered_set<const Decl*> wholeEnums; // (their members come and go with them)
  for (const DeclaredEnum* d : removedEnums)
    if (wholeEnums.insert(d->e); !wholeEnum(*d, oldTokens))
      return why = wholeEnumRefused, false;
  for (const DeclaredEnum* d : addedEnums)
    if (wholeEnums.insert(d->e); !wholeEnum(*d, out.tokens))
      return why = wholeEnumRefused, false;
  std::erase_if(oldFunctions, [&](const DeclaredFunction& d) { return wholeEnums.count(d.container) != 0; });
  std::erase_if(newFunctions, [&](const DeclaredFunction& d) { return wholeEnums.count(d.container) != 0; });
  // A kept function whose tokens all have places, side by side, at a new function's: the same. Several functions the parser
  // declares share their tokens: an enumeration's generated members (str(), fromStr(), isValid() ...: Decl::builtin) all span
  // it from its first token, and the operator== a defaulted operator<=> implies is at the <=>'s place. So a kept function is
  // paired with the one at its place that is the same declaration, its kind and name the same, and each new one with one
  // kept one. (Until 2026-12-07 the new function at a place was one, the last there: an enumeration's other generated
  // members, and a <=> beside its ==, counted as added, so that any function or data member added or taken out in a file
  // that declares an enum class, or a defaulted <=>, built the program from scratch, "an enumeration changed": found on
  // OpenTTD's vehicle_base.kpp, whose enum class VehState is beside Vehicle.) A function made private to its file, or global,
  // is not the same: its name moves between the program's index and its file's private scope, so it is taken out and added.
  auto sameDeclaration = [](const FunctionDecl* a, const FunctionDecl* b)
  {
    if (a->builtin != b->builtin || a->filePrivate != b->filePrivate || a->audience != b->audience || a->audienceList != b->audienceList ||
        a->name.parts.size() != b->name.parts.size())
      return false;
    if (a->name.empty())
      return true;
    const NamePart& x = a->name.last();
    const NamePart& y = b->name.last();
    return x.symbol == y.symbol && x.special == y.special && x.opToken == y.opToken;
  };
  std::unordered_map<uint32_t, std::vector<const DeclaredFunction*>> newByToken; // a first token -> the new functions there
  for (const DeclaredFunction& d : newFunctions)
    newByToken[declarationStart(out.tokens, d.f)].push_back(&d);
  std::unordered_set<const FunctionDecl*> pairedNew;
  std::vector<const DeclaredFunction*> removed;
  for (const DeclaredFunction& d : oldFunctions)
  {
    if (d.f->builtin && keptEnums.count(d.container))
      continue; // (kept with its enumeration)
    uint32_t s = declarationStart(oldTokens, d.f), e = d.f->endToken;
    bool same = e > s && e <= out.map.size() && out.map[s] != UINT32_MAX;
    for (uint32_t k = s; same && k < e; ++k)
      same = out.map[k] == out.map[s] + (k - s);
    const FunctionDecl* paired = nullptr;
    if (auto it = same ? newByToken.find(out.map[s]) : newByToken.end(); it != newByToken.end())
      for (const DeclaredFunction* candidate : it->second)
        if (!paired && candidate->f->endToken == out.map[s] + (e - s) && !pairedNew.count(candidate->f) &&
            sameDeclaration(d.f, candidate->f))
          paired = candidate->f;
    if (paired)
    {
      pairedNew.insert(paired);
      continue;
    }
    removed.push_back(&d);
    for (uint32_t k = s; k < e && k < oldCovered.size(); ++k)
      oldCovered[k] = true;
  }
  std::vector<const DeclaredFunction*> added;
  for (const DeclaredFunction& d : newFunctions)
    if (!pairedNew.count(d.f) && !(d.f->builtin && keptNewEnums.count(d.container)))
    {
      added.push_back(&d);
      for (uint32_t k = declarationStart(out.tokens, d.f); k < d.f->endToken && k < newCovered.size(); ++k)
        newCovered[k] = true;
    }
  // Data members likewise (a class's layout edit), a declaration at a time: its declarators all
  // start at its first token and share its type's nodes (`MapPosition start, goal;`), so they are
  // kept, removed or added together. A kept declaration whose tokens all have places side by side
  // at a new one's is the same, the others removed, the new ones not paired added.
  struct MemberDeclaration
  {
    std::vector<const DeclaredMember*> declarators;
    uint32_t end = 0; // one past its `;`
  };
  auto declarationsOf = [](const std::vector<DeclaredMember>& members, const std::vector<Token>& tokens)
  {
    std::map<uint32_t, MemberDeclaration> byToken;
    for (const DeclaredMember& d : members)
    {
      MemberDeclaration& m = byToken[withAttributes(tokens, d.v->token)];
      m.declarators.push_back(&d);
      m.end = std::max(m.end, memberEnd(d.v, tokens));
    }
    return byToken;
  };
  std::map<uint32_t, MemberDeclaration> oldDeclarations = declarationsOf(oldMembers, oldTokens), newDeclarations = declarationsOf(newMembers, out.tokens);
  std::unordered_set<uint32_t> pairedNewDeclarations;
  std::vector<const DeclaredMember*> removedMembers, addedMembers;
  for (auto& [s, m] : oldDeclarations)
  {
    uint32_t e = m.end;
    bool same = e > s && e <= out.map.size() && out.map[s] != UINT32_MAX;
    for (uint32_t k = s; same && k < e; ++k)
      same = out.map[k] == out.map[s] + (k - s);
    auto it = same ? newDeclarations.find(out.map[s]) : newDeclarations.end();
    if (it != newDeclarations.end() && it->second.end == out.map[s] + (e - s) && it->second.declarators.size() == m.declarators.size())
    {
      pairedNewDeclarations.insert(it->first);
      continue;
    }
    removedMembers.insert(removedMembers.end(), m.declarators.begin(), m.declarators.end());
    for (uint32_t k = s; k < e && k < oldCovered.size(); ++k)
      oldCovered[k] = true;
  }
  for (auto& [s, m] : newDeclarations)
    if (!pairedNewDeclarations.count(s))
    {
      addedMembers.insert(addedMembers.end(), m.declarators.begin(), m.declarators.end());
      for (uint32_t k = s; k < m.end && k < newCovered.size(); ++k)
        newCovered[k] = true;
    }
  // Aliases, static_asserts and a `;` alone: each kept where its tokens have places side by side, those of a new one. (Until
  // 2026-12-22 one added or taken out was a build from scratch, "a change outside whole functions and data members": specs
  // kpp/server_static_assert_added_and_taken_out_is_incremental, kpp/server_alias_added_and_taken_out_is_incremental.)
  std::vector<const DeclaredAside*> removedAside, addedAside;
  {
    std::unordered_map<uint32_t, const DeclaredAside*> newAt; // a new one's first token -> it
    for (const DeclaredAside& d : newAside)
      newAt[withAttributes(out.tokens, d.d->token)] = &d;
    std::unordered_set<const Decl*> paired;
    for (const DeclaredAside& d : oldAside)
    {
      const uint32_t s = withAttributes(oldTokens, d.d->token), e = d.d->endToken;
      if (contiguous(s, e))
        if (auto it = newAt.find(out.map[s]); it != newAt.end() && it->second->d->kind == d.d->kind && it->second->d->endToken == out.map[s] + (e - s))
        {
          paired.insert(it->second->d);
          continue;
        }
      removedAside.push_back(&d);
      for (uint32_t k = s; k < e && k < oldCovered.size(); ++k)
        oldCovered[k] = true;
    }
    for (const DeclaredAside& d : newAside)
      if (!paired.count(d.d))
      {
        addedAside.push_back(&d);
        for (uint32_t k = withAttributes(out.tokens, d.d->token); k < d.d->endToken && k < newCovered.size(); ++k)
          newCovered[k] = true;
      }
  }
  // Access labels (`private:`, `protected(package):`) are no declaration's tokens: the edit may put them in, move them and take
  // them out. What they give the members the edit keeps is compared once they are grafted (graftFunctions). (Until 2026-12-22 a
  // label added or taken out was a build from scratch, likewise: spec kpp/server_access_label_added_and_taken_out_is_incremental.)
  bool labelsChanged = false;
  auto coverLabels = [&](const std::vector<Decl*>& containers, const std::vector<Token>& tokens, std::vector<bool>& covered, auto&& gone)
  {
    for (const Decl* d : containers)
    {
      if (d->kind != NodeKind::ClassDecl || wholeClasses.count(d))
        continue;
      const ClassSpan span = spanOf(static_cast<const ClassDecl*>(d), tokens);
      if (span.open == UINT32_MAX || span.close == UINT32_MAX)
        continue;
      int depth = 0;
      for (uint32_t k = span.open + 1; k < span.close; ++k)
      {
        const Token& t = tokens[k];
        if (t.is(P::LParen) || t.is(P::LBracket) || t.is(P::LBrace))
          ++depth;
        else if (t.is(P::RParen) || t.is(P::RBracket) || t.is(P::RBrace))
          --depth;
        if (depth != 0 || !(t.is(Kw::public_) || t.is(Kw::private_) || t.is(Kw::protected_)))
          continue;
        uint32_t end = k + 1;
        if (tokens[end].is(P::LParen)) // (an audience: `private(package):`, `protected(Tests, Editor):`)
        {
          int inside = 0;
          do
            inside += tokens[end].is(P::LParen) ? 1 : tokens[end].is(P::RParen) ? -1 : 0;
          while (++end < span.close && inside > 0);
        }
        if (end >= span.close || !tokens[end].is(P::Colon))
          continue;
        for (uint32_t l = k; l <= end; ++l)
        {
          labelsChanged = labelsChanged || gone(l);
          covered[l] = true;
        }
        k = end;
      }
    }
  };
  {
    std::vector<bool> kept(out.tokens.size(), false);
    for (uint32_t m : out.map)
      if (m != UINT32_MAX)
        kept[m] = true;
    coverLabels(oldContainers, oldTokens, oldCovered, [&](uint32_t k) { return out.map[k] == UINT32_MAX; });
    coverLabels(newContainers, out.tokens, newCovered, [&](uint32_t k) { return !kept[k]; });
  }
  // Each new class's or namespace's kept one, by its first token's place.
  std::unordered_map<uint32_t, Decl*> keptContainerAt; // new token -> kept container there
  for (Decl* c : oldContainers)
    if (c->token < out.map.size() && out.map[c->token] != UINT32_MAX)
      keptContainerAt[out.map[c->token]] = c;
  for (auto& [ns, container] : out.addedNamespaces) // (a block put in is a kept one's like once it is)
    keptContainerAt[ns->token] = ns;
  // A function whose definition alone changed (its body, a constructor's member initializers), beside what else the edit
  // changed: one taken out and one added that are the same declaration, token for token up to the definition (definitionStart),
  // at the same place among what the edit keeps. It is kept, and takes the new one's definition as a function of a file that
  // changed inside bodies alone does (graftDefinition): what names or calls it reads the declaration it had, whatever kind of
  // function it is. Until 2026-12-22 it was taken out and added, which only a function read by its name alone can be: with a
  // function or a data member added in the file, an edit of a constructor's, a destructor's or an operator's body was a build
  // from scratch (specs kpp/server_function_edited_beside_a_function_added_is_incremental, ...).
  // So is a namespace's or a class's static variable whose initializer alone changed, as in a file that changed inside bodies and
  // initializers alone (collectBodies). Until 2026-12-23 it was taken out and added, which only a constexpr one can be.
  {
    struct Candidate
    {
      const Decl* d;
      const Decl* container; // the kept one
      uint32_t start, end;   // (one past its last token)
      Body body;
    };
    auto candidatesOf = [&](const std::vector<const DeclaredFunction*>& functions, const std::vector<const DeclaredMember*>& variables,
                            const std::vector<Token>& tokens, bool fresh)
    {
      std::vector<Candidate> candidates;
      auto add = [&](Candidate c)
      {
        if (fresh && c.container)
        {
          auto it = keptContainerAt.find(c.container->token);
          if (it == keptContainerAt.end() || it->second->kind != c.container->kind)
            return;
          c.container = it->second;
        }
        candidates.push_back(c);
      };
      for (const DeclaredFunction* d : functions)
      {
        Candidate c{d->f, d->container, declarationStart(tokens, d->f), d->f->endToken, {}};
        bool unclosed = false;
        if (!d->f->builtin && bodyOf(d->f, tokens, d->templated, c.body, unclosed) && c.body.eligible && c.end == c.body.close + 1)
          add(c);
      }
      for (size_t k = 0; k < variables.size(); ++k)
      {
        const DeclaredMember& d = *variables[k];
        // (a data member's initializer is its class's layout's default; those of one declaration are side by side)
        auto beside = [&](size_t other) { return other < variables.size() && variables[other]->v->token == d.v->token; };
        const bool several = beside(k - 1) || beside(k + 1);
        const bool isStatic = !d.container || d.container->kind == NodeKind::NamespaceDecl ||
                              (d.container->kind == NodeKind::ClassDecl && (d.v->flags & DF_Static));
        const uint32_t open = isStatic ? initializerStart(d.v, tokens, several) : UINT32_MAX;
        if (open == UINT32_MAX || !initializerEligible(d.v, open, tokens, d.templated))
          continue;
        Candidate c{d.v, d.container, withAttributes(tokens, d.v->token), d.v->endToken + 1,
                    Body{nullptr, open, d.v->endToken - 1, true, false, false}};
        c.body.v = d.v;
        add(c);
      }
      std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) { return a.start < b.start; });
      return candidates;
    };
    const std::vector<Candidate> was = candidatesOf(removed, removedMembers, oldTokens, false),
                                 now = candidatesOf(added, addedMembers, out.tokens, true);
    auto sameTokens = [&](uint32_t from, uint32_t to, uint32_t newFrom, uint32_t newTo)
    {
      bool same = to - from == newTo - newFrom;
      for (uint32_t k = 0; same && k < to - from; ++k)
        same = sameToken(oldTokens[from + k], oldText, out.tokens[newFrom + k], out.text);
      return same;
    };
    std::map<std::pair<const Decl*, uint32_t>, std::vector<size_t>> nowByName; // (kept container, name) -> the new ones
    auto nameOf = [](const Candidate& c)
    {
      const QualifiedName& name = c.body.v ? c.body.v->name : c.body.f->name;
      return name.empty() ? UINT32_MAX : name.last().symbol;
    };
    auto sameDeclared = [&](const Candidate& a, const Candidate& b)
    {
      if (a.body.v || b.body.v)
        return a.body.v && b.body.v && a.d->filePrivate == b.d->filePrivate && a.d->audience == b.d->audience &&
               a.d->audienceList == b.d->audienceList;
      return sameDeclaration(a.body.f, b.body.f);
    };
    for (size_t j = 0; j < now.size(); ++j)
      nowByName[{now[j].container, nameOf(now[j])}].push_back(j);
    // (two alike, each with a `when` of its own, are not told apart)
    std::vector<size_t> pairOf(was.size(), SIZE_MAX), pairs(now.size(), 0);
    for (size_t i = 0; i < was.size(); ++i)
      if (auto it = nowByName.find({was[i].container, nameOf(was[i])}); it != nowByName.end())
      {
        size_t found = 0;
        for (size_t j : it->second)
          if (sameDeclared(was[i], now[j]) && sameTokens(was[i].start, was[i].body.open, now[j].start, now[j].body.open))
            ++found, ++pairs[j], pairOf[i] = j;
        if (found != 1)
          pairOf[i] = SIZE_MAX;
      }
    // The new place of the last token kept before each old one, and of the first kept from it on: the pair's place among them.
    std::vector<int64_t> keptBefore(oldTokens.size() + 1, -1), keptFrom(oldTokens.size() + 1, INT64_MAX);
    std::vector<uint32_t> cameFrom(out.tokens.size(), UINT32_MAX); // a new token -> the old one with its place
    if (!was.empty() && !now.empty())
    {
      auto isKept = [&](size_t k) { return !oldCovered[k] && out.map[k] != UINT32_MAX; };
      for (size_t k = 0; k < oldTokens.size(); ++k)
        keptBefore[k + 1] = isKept(k) ? std::max<int64_t>(keptBefore[k], out.map[k]) : keptBefore[k];
      for (size_t k = oldTokens.size(); k-- > 0;)
        keptFrom[k] = isKept(k) ? std::min<int64_t>(keptFrom[k + 1], out.map[k]) : keptFrom[k + 1];
      for (size_t k = 0; k < out.map.size(); ++k)
        if (out.map[k] != UINT32_MAX)
          cameFrom[out.map[k]] = uint32_t(k);
    }
    std::unordered_set<const Decl*> paired;
    uint32_t after = 0; // (the end of the pair before)
    for (size_t i = 0; i < was.size(); ++i)
    {
      if (pairOf[i] == SIZE_MAX || pairs[pairOf[i]] != 1)
        continue;
      const Candidate &a = was[i], &b = now[pairOf[i]];
      const uint32_t end = a.end, newEnd = b.end;
      if (b.start < after || keptBefore[a.start] >= int64_t(b.start) || keptFrom[end] < int64_t(newEnd))
        continue;
      after = newEnd;
      // The tokens of its declaration have the new one's places, one by one, those of the old definition the places a diff of the
      // two gives them, and no other token (another function's taken out) a place in it.
      for (uint32_t t = b.start; t < newEnd; ++t)
        if (cameFrom[t] != UINT32_MAX)
          out.map[cameFrom[t]] = UINT32_MAX;
      for (uint32_t k = a.start; k < end; ++k)
        if (out.map[k] != UINT32_MAX)
        {
          cameFrom[out.map[k]] = UINT32_MAX;
          out.map[k] = UINT32_MAX;
        }
      const bool same = sameTokens(a.body.open, end, b.body.open, newEnd); // (it moved beside its like, which the diff took it for)
      for (uint32_t k = a.start; k < (same ? end : a.body.open); ++k)
      {
        out.map[k] = b.start + (k - a.start);
        oldCovered[k] = newCovered[out.map[k]] = false;
      }
      if (!same)
      {
        runMap(oldTokens, oldText, a.body.open, end, out.tokens, out.text, b.body.open, newEnd, out.map);
        out.bodies.push_back({a.body, b.body});
      }
      paired.insert(a.d);
      paired.insert(b.d);
    }
    for (auto* list : {&removed, &added})
      std::erase_if(*list, [&](const DeclaredFunction* d) { return paired.count(d->f) != 0; });
    for (auto* list : {&removedMembers, &addedMembers})
      std::erase_if(*list, [&](const DeclaredMember* d) { return paired.count(d->v) != 0; });
  }
  if (removed.empty() && added.empty() && out.bodies.empty() && removedMembers.empty() && addedMembers.empty() && removedClasses.empty() &&
      addedClasses.empty() && removedEnums.empty() && addedEnums.empty() && out.enumEdits.empty() && removedAside.empty() && addedAside.empty() &&
      out.removedNamespaces.empty() && out.addedNamespaces.empty() && !labelsChanged)
    return why = "no function, data member, class, enumerator, alias, static_assert, namespace or access label changed", false;
  // Everything else the same: every token gone is a removed function's, every new one an added one's.
  std::vector<bool> reached(out.tokens.size(), false);
  for (size_t k = 0; k < out.map.size(); ++k)
    if (out.map[k] != UINT32_MAX)
      reached[out.map[k]] = true;
    else if (!oldCovered[k])
      return why = "a change outside whole functions and data members", false;
  for (size_t k = 0; k < reached.size(); ++k)
    if (!reached[k] && !newCovered[k])
      return why = "a change outside whole functions and data members", false;
  for (const DeclaredMember* d : removedMembers)
    if (!plainDataMember(*d) && !plainStaticMember(*d, oldTokens, removedMembers) && !plainVariable(*d, oldTokens, removedMembers))
      return why = "a removed or changed variable: a data member of a template or a union, a static member's definition outside its class, a "
                   "thread_local or `extern` one, one that a template declares, one of several that a declaration has, or an alias",
             false;
  for (const DeclaredMember* d : addedMembers)
    if (!plainDataMember(*d) && !plainStaticMember(*d, out.tokens, addedMembers) && !plainVariable(*d, out.tokens, addedMembers))
      return why = "an added or changed variable: a data member of a template or a union, a static member's definition outside its class, a "
                   "thread_local or `extern` one, one that a template declares, one of several that a declaration has, or an alias",
             false;
  // (a static member's definition outside its class, `i32 Table::made = 7;`, is attached to it by a whole index)
  for (const DeclaredMember* d : removedMembers)
    if ((d->v->flags & DF_Static) && kept.global->definitionOf(d->v) != d->v)
      return why = "a removed or changed static data member with a definition outside its class", false;
  for (const auto* list : {&removedAside, &addedAside})
    for (const DeclaredAside* d : *list)
      if (!plainAside(*d))
        return why = "an added, removed or changed alias or static_assert of a template or a union, under a `when`, a private or deprecated "
                     "alias, or a static_assert with a lambda", false;
  // An enumeration's generated members (str(), fromStr(), isValid() ...: Decl::builtin) span it, from `enum` to its `}`: one
  // removed or added is its own text edited, its underlying type or an enumerator's value, which a size, a static_assert or
  // a conversion reads through the type, not by a name (kovarex, 2026-11-21: the game's saveEnum<SelectionMode> kept the
  // old size's error after `enum class SelectionMode : u8`, and codegen kept its old size and values).
  for (const auto* list : {&removed, &added})
    for (const DeclaredFunction* d : *list)
      if (d->f->builtin)
        return why = "an enumeration changed (its underlying type, an enumerator or a member)", false;
  for (const DeclaredFunction* d : removed)
    if (!plainFunction(*d) && !plainOverride(*d) && !plainFunctionTemplate(*d) && !plainSpecialMember(*d))
      return why = "a removed or changed function others may read without its name (a friend, an operator of a namespace, an explicit specialization, a "
                   "class template's member, or a constructor, a destructor or an operator defined outside its class)", false;
  for (const DeclaredFunction* d : added)
    if (!plainFunction(*d) && !plainOverride(*d) && !plainFunctionTemplate(*d) && !plainSpecialMember(*d))
      return why = "an added or changed function others may read without its name (a friend, an operator of a namespace, an explicit specialization, a "
                   "class template's member, or a constructor, a destructor or an operator defined outside its class)", false;
  // `void g(int a, int b = 5); void g(int a = 4, int b) { ... }`: each declaration of a function whose default arguments are
  // split over its declarations holds them all, the others' taken in (ParamDecl::inheritedDefault), which a whole index merges
  // (GlobalScope::mergeDefaultArguments). One of them removed or added, edited or moved, is built whole: until 2026-12-12 a kept
  // declaration went on reading a removed one's default, at its old token's place in the new text (`a = 4` edited to
  // `a = 40 + 2`: the program took 40), and an added one had its own defaults alone ("g takes at least 1 argument").
  std::unordered_set<uint32_t> splitNames; // (in this file, as the merge reads the declarations of one file)
  for (const ParsedFile* parsed : {&old, static_cast<const ParsedFile*>(out.parsed.get())})
    for (const FunctionDecl* f : parsed->splitDefaults)
      if (!f->name.empty())
        splitNames.insert(f->name.last().symbol);
  for (const auto* list : {&removed, &added})
    for (const DeclaredFunction* d : *list)
      if (!d->f->name.empty() && splitNames.count(d->f->name.last().symbol))
        return why = "a function's default arguments are split over its declarations, one of which changed", false;
  // A member template that an explicit specialization outside its class gives a body for some arguments: `template<> i32
  // Plain::get(const char* at) { ... }`. Which template that is, and whether it is static, is told where the whole index attaches
  // the definition (GlobalScope::finishIndex), so such a template changed, put in or taken out is a build from scratch (spec
  // kpp/server_member_template_with_a_specialization_outside_its_class_follows_its_edit).
  auto specializedOutside = [&](const Decl* container, const FunctionDecl* f)
  {
    if (!container || container->kind == NodeKind::NamespaceDecl || f->templateParams.empty() || f->name.empty())
      return false;
    const std::vector<FunctionDecl*> outside = kept.global->outOfLineDefinitions(container);
    return std::any_of(outside.begin(), outside.end(), [&](const FunctionDecl* s)
                       { return (s->flags & DF_Specialization) && s->name.last().symbol == f->name.last().symbol; });
  };
  for (const auto* list : {&removed, &added})
    for (const DeclaredFunction* d : *list)
    {
      const Decl* container = d->container;
      if (container && list == &added)
        if (auto it = keptContainerAt.find(container->token); it != keptContainerAt.end())
          container = it->second;
      if (specializedOutside(container, d->f))
        return why = "a member template changed, was added or removed, of which an explicit specialization is defined outside its class", false;
    }
  // A kept class whose head is at a new class's is that class only when its `}` is at the new one's too (as a class of a
  // namespace is kept above). A class in a class has its members paired one by one: a data member's anonymous struct added
  // above another (`struct { i64 w; } extra;` above `struct { i32 a; } inner;`) can take the kept struct's head while the
  // kept struct's members stay paired with their own, in the other struct (until 2026-12-12 the kept struct took the added
  // one's members beside its own, and the server's build said that a struct was not declared).
  for (Decl* c : newContainers)
    if (auto it = keptContainerAt.find(c->token); c->kind == NodeKind::ClassDecl && it != keptContainerAt.end() &&
                                                  it->second->kind == NodeKind::ClassDecl && !wholeClasses.count(c) &&
                                                  !wholeClasses.count(it->second))
    {
      ClassSpan was = spanOf(static_cast<ClassDecl*>(it->second), oldTokens);
      ClassSpan now = spanOf(static_cast<ClassDecl*>(c), out.tokens);
      if ((was.close == UINT32_MAX) != (now.close == UINT32_MAX) ||
          (was.close != UINT32_MAX && (was.close >= out.map.size() || out.map[was.close] != now.close)))
        return why = "a kept class's head and its end are two new classes' places", false;
      if (labelsChanged)
        out.classes.push_back({static_cast<ClassDecl*>(it->second), static_cast<ClassDecl*>(c)});
    }
  // (a list on a label of a class added or taken out, its names looked up from that class)
  for (size_t k = 0; k < old.audienceLists.size(); ++k)
    if (const Decl *was = old.audienceLists[k].in, *now = out.parsed->audienceLists[k].in; was || now)
      if (auto it = now ? keptContainerAt.find(now->token) : keptContainerAt.end(); it == keptContainerAt.end() || it->second != was)
        return why = listsChanged, false;
  for (const DeclaredFunction* d : added)
  {
    Decl* keptContainer = nullptr;
    if (d->container)
    {
      auto it = keptContainerAt.find(d->container->token);
      if (it == keptContainerAt.end() || it->second->kind != d->container->kind)
        return why = "an added function's class or namespace is new", false;
      keptContainer = it->second;
    }
    out.added.push_back({d->f, keptContainer});
  }
  // An elaborated type specifier (`class Cache* getCache();`, ParsedFile::elaboratedNames) declares its class where the lookup from
  // it finds none and its namespace has nothing of the name (GlobalScope::finishIndex, declareElaborated), which only a whole index
  // decides: one in a declaration added or taken out is built whole, and so is a function of a namespace added or taken out that
  // has the name of one, anywhere in the program (the lookup passes over functions, the namespace's entries do not; an added class
  // of the name is below). A kept one names what it named, and the class it declared is at its place (remapKeptFile).
  for (const ParsedFile::ElaboratedName& e : old.elaboratedNames)
    if (e.type->token < oldCovered.size() && oldCovered[e.type->token])
      return why = "a declaration taken out has an elaborated type specifier, which may have declared a class", false;
  for (const ParsedFile::ElaboratedName& e : out.parsed->elaboratedNames)
    if (e.type->token < newCovered.size() && newCovered[e.type->token])
      return why = "an added declaration has an elaborated type specifier, which may declare a class", false;
  if (old.elaboratedNames.size() != out.parsed->elaboratedNames.size())
    return why = "the elaborated type specifiers kept are not the same", false;
  for (const auto* list : {&added, &removed})
    for (const DeclaredFunction* d : *list)
      if ((!d->container || d->container->kind == NodeKind::NamespaceDecl) && !d->f->name.empty() &&
          kept.global->namedByElaborated(d->f->name.last().symbol))
        return why = "an added or removed function of a namespace has an elaborated type specifier's name, which decides whether it declares a class", false;
  // (A private one's name is in its file's private scope, which indexFunctions makes with the file's first private name and
  // unindexFunction takes it out of; a name made private or global is removed as the one and added as the other.)
  // A scoped library's top-level function is in the library's namespace, whose declaration only a
  // whole index makes (design.md 16).
  if (out.parsed->libraryScope != UINT32_MAX)
    for (const auto* list : {&added, &removed})
      for (const DeclaredFunction* d : *list)
        if (!d->container)
          return why = "an added or removed function is a top-level one of a scoped library", false;
  // A package's or a library's function (design.md 15), or one of a list of functions and classes, is in the scope of its
  // audience's names, which other files' code looks through too: a whole index takes it, as any audience added, taken out or
  // changed.
  for (const auto* list : {&added, &removed})
    for (const DeclaredFunction* d : *list)
      for (const Decl* p = d->f; p; p = p->parent)
        if (p->audience)
          return why = "an added or removed function is a package's, a library's or a list's of functions and classes (private(package), "
                       "private(library), private(Inserter::update))",
                 false;
  for (const DeclaredFunction* d : removed)
    out.removed.push_back({d->f, d->container});
  for (const DeclaredMember* d : addedMembers)
  {
    // (a variable of a namespace: its kept namespace, or the top level; plainVariable)
    if (!d->container || d->container->kind == NodeKind::NamespaceDecl)
    {
      Decl* keptContainer = nullptr;
      if (d->container)
      {
        auto it = keptContainerAt.find(d->container->token);
        if (it == keptContainerAt.end() || it->second->kind != NodeKind::NamespaceDecl)
          return why = "an added variable's namespace is new", false;
        keptContainer = it->second;
      }
      else if (out.parsed->libraryScope != UINT32_MAX)
        return why = "an added or removed variable is a top-level one of a scoped library", false;
      if (!d->v->name.empty() && kept.global->namedByElaborated(d->v->name.last().symbol))
        return why = "an added or removed variable has an elaborated type specifier's name, which decides whether it declares a class", false;
      out.addedVariables.push_back({d->v, keptContainer});
      continue;
    }
    auto it = keptContainerAt.find(d->container->token);
    if (it == keptContainerAt.end() || it->second->kind != NodeKind::ClassDecl)
      return why = "an added data member's class is new", false;
    out.addedMembers.push_back({d->v, static_cast<ClassDecl*>(it->second)});
  }
  for (const DeclaredMember* d : removedMembers)
  {
    if (!d->container || d->container->kind == NodeKind::NamespaceDecl)
    {
      if (!d->container && out.parsed->libraryScope != UINT32_MAX)
        return why = "an added or removed variable is a top-level one of a scoped library", false;
      if (!d->v->name.empty() && kept.global->namedByElaborated(d->v->name.last().symbol))
        return why = "an added or removed variable has an elaborated type specifier's name, which decides whether it declares a class", false;
      out.removedVariables.push_back({d->v, d->container});
      continue;
    }
    out.removedMembers.push_back({d->v, static_cast<ClassDecl*>(d->container)});
  }
  std::unordered_set<const Decl*> removedSet; // (the classes, enumerations and aliases taken out)
  for (const DeclaredClass* d : removedClasses)
    removedSet.insert(d->c);
  for (const DeclaredEnum* d : removedEnums)
    removedSet.insert(d->e);
  for (const DeclaredAside* d : removedAside)
    removedSet.insert(d->d);
  // An alias's name declared elsewhere where it is (again, or as a class: a clash) is left to a whole index, as a class's is,
  // and so is a scoped library's top-level one. (The names put in: namesPutInStand.)
  for (const auto* list : {&removedAside, &addedAside})
    for (const DeclaredAside* d : *list)
    {
      const bool adds = list == &addedAside;
      Decl* container = d->container;
      if (adds && container)
      {
        auto it = keptContainerAt.find(container->token);
        if (it == keptContainerAt.end() || it->second->kind != container->kind)
          return why = "an added alias's or static_assert's class or namespace is new", false;
        container = it->second;
      }
      if (d->d->kind == NodeKind::UsingAliasDecl)
      {
        const uint32_t name = static_cast<const UsingAliasDecl*>(d->d)->name;
        if (!container && out.parsed->libraryScope != UINT32_MAX)
          return why = "an added or removed alias is a top-level one of a scoped library", false;
        static constexpr const char* elsewhere = "an added or removed alias's name is declared elsewhere beside it too";
        if (adds)
          out.addedNames.push_back({container, name, elsewhere});
        else if (!kept.global->declaredOnlyBy(container, name, removedSet))
          return why = elsewhere, false;
        if (kept.global->namedByElaborated(name))
          return why = "an added or removed alias has an elaborated type specifier's name, which decides whether it declares a class", false;
      }
      (adds ? out.addedAside : out.removedAside).push_back({d->d, container});
    }
  // So is an enumeration's name.
  for (const auto* list : {&removedEnums, &addedEnums})
    for (const DeclaredEnum* d : *list)
    {
      const bool adds = list == &addedEnums;
      Decl* container = d->container;
      if (adds && container)
      {
        auto it = keptContainerAt.find(container->token);
        if (it == keptContainerAt.end() || it->second->kind != container->kind)
          return why = "an added enumeration's class or namespace is new", false;
        container = it->second;
      }
      const uint32_t name = d->e->name.last().symbol;
      if (!container && out.parsed->libraryScope != UINT32_MAX)
        return why = "an added or removed enumeration is a top-level one of a scoped library", false;
      for (const Decl* p = d->container; p; p = p->parent)
        if (p->audience)
          return why = "an added or removed enumeration is in a class that is private to a package, a library or a list of functions and classes", false;
      static constexpr const char* elsewhere = "an added or removed enumeration's name is declared elsewhere beside it too";
      if (adds)
        out.addedNames.push_back({container, name, elsewhere});
      else if (!kept.global->declaredOnlyBy(container, name, removedSet))
        return why = elsewhere, false;
      if (kept.global->namedByElaborated(name))
        return why = "an added or removed enumeration has an elaborated type specifier's name, which decides whether it declares a class", false;
      if (adds)
        for (const Decl* m : d->e->members)
          if (std::find(out.parsed->splitDefaults.begin(), out.parsed->splitDefaults.end(), m) != out.parsed->splitDefaults.end())
            return why = "an added enumeration has a function with some of its default arguments", false;
      (adds ? out.addedEnums : out.removedEnums).push_back({d->e, container});
    }
  if (!removedClasses.empty() || !addedClasses.empty())
  {
    // A class's name declared elsewhere beside it (a forward declaration, another definition: a clash) is left to a whole
    // index, and so is a scoped library's top-level class (its namespace is the library's, design.md 16).
    for (const auto* list : {&removedClasses, &addedClasses})
      for (const DeclaredClass* d : *list)
        for (const Decl* p = d->container; p; p = p->parent)
          if (p->audience)
            return why = "an added or removed class is in a class that is private to a package, a library or a list of functions and classes", false;
    auto namedInside = [&](const ClassDecl* c) // (looked up in a class derived from it too)
    {
      bool named = false;
      forEachMember(c, [&](const Decl* m)
      {
        const uint32_t name = typeNameOf(m);
        named = named || (name != UINT32_MAX && kept.global->namedByElaborated(name));
      });
      return named;
    };
    for (const DeclaredClass* d : removedClasses)
    {
      if (!d->container && out.parsed->libraryScope != UINT32_MAX)
        return why = "a removed class is a top-level one of a scoped library", false;
      if (!kept.global->declaredOnlyBy(d->container, d->c->name.last().symbol, removedSet))
        return why = "a removed class's name is declared elsewhere beside it too", false;
      if (kept.global->namedByElaborated(d->c->name.last().symbol) || namedInside(d->c))
        return why = "a removed class's name or one in it is an elaborated type specifier's, which may declare it then", false;
      out.removedClasses.push_back({d->c, d->container});
    }
    for (const DeclaredClass* d : addedClasses)
    {
      if (!d->container && out.parsed->libraryScope != UINT32_MAX)
        return why = "an added class is a top-level one of a scoped library", false;
      Decl* keptContainer = nullptr;
      if (d->container)
      {
        auto it = keptContainerAt.find(d->container->token);
        if (it == keptContainerAt.end() || it->second->kind != d->container->kind)
          return why = "an added class's namespace or class is new", false;
        keptContainer = it->second;
      }
      out.addedNames.push_back({keptContainer, d->c->name.last().symbol, "an added class's name is declared elsewhere beside it too"});
      if (kept.global->namedByElaborated(d->c->name.last().symbol) || namedInside(d->c))
        return why = "an added class's name or one in it is an elaborated type specifier's, which may name it instead of what it named or declared",
               false;
      bool split = false;
      forEachMember(d->c, [&](const Decl* m)
      {
        split = split || std::find(out.parsed->splitDefaults.begin(), out.parsed->splitDefaults.end(), m) != out.parsed->splitDefaults.end();
      });
      if (split)
        return why = "an added class has a member function with some of its default arguments", false;
      out.addedClasses.push_back({d->c, keptContainer});
    }
  }
  return true;
}

// Which of a class's members the parser makes once it has read the others, which a parse puts after them, whatever their tokens:
// 1 the operator== a defaulted <=> declares (Parser::implicitEquality, its tokens the <=>'s), 2 the alias super (implicitSuper,
// its token its base's); 0 any other.
static int madeAfterMembers(const ClassDecl* cls, const std::vector<Decl*>& members, const Decl* m)
{
  if (m->kind == NodeKind::UsingAliasDecl && !cls->bases.empty() && static_cast<const UsingAliasDecl*>(m)->type == cls->bases[0].type)
    return 2;
  auto isOperator = [](const Decl* d, P op)
  {
    if (d->kind != NodeKind::FunctionDecl)
      return false;
    const QualifiedName& name = static_cast<const FunctionDecl*>(d)->name;
    return name.parts.size() == 1 && name.last().special == 2 && P(name.last().opToken) == op;
  };
  if (!isOperator(m, P::EqEq) || !(m->flags & DF_Default))
    return 0;
  for (const Decl* d : members)
    if (d != m && d->token == m->token && isOperator(d, P::Spaceship))
      return 1;
  return 0;
}

Span<Decl*> withFunctions(Span<Decl*> list, const std::unordered_set<const Decl*>& removed, const std::vector<Decl*>& added,
                          Arena& arena, const ClassDecl* cls)
{
  std::vector<Decl*> out;
  for (Decl* d : list)
    if (!removed.count(d))
      out.push_back(d);
  out.insert(out.end(), added.begin(), added.end());
  // (Until 2026-12-14 by their tokens alone: a member grafted into a class with a base put its super first, which a parse puts
  // last, and the class's member functions' places moved by one; the definitions the server kept named their declarations by
  // their old places (Emitter::debugMethod), and a Windows build's debug definition of the class left one out: spec
  // kpp/server_member_function_added_to_a_derived_class_keeps_the_class_s_debug_methods.)
  std::unordered_map<const Decl*, int> last;
  if (cls)
    for (const Decl* d : out)
      if (int rank = madeAfterMembers(cls, out, d))
        last[d] = rank;
  auto rankOf = [&](const Decl* d)
  {
    auto it = last.find(d);
    return it == last.end() ? 0 : it->second;
  };
  std::stable_sort(out.begin(), out.end(), [&](const Decl* a, const Decl* b)
  {
    int ra = rankOf(a), rb = rankOf(b);
    return ra != rb ? ra < rb : a->token < b->token;
  });
  Span<Decl*> span;
  span.count = uint32_t(out.size());
  span.data = static_cast<Decl**>(arena.allocate(sizeof(Decl*) * std::max<size_t>(1, out.size()), alignof(Decl*)));
  std::copy(out.begin(), out.end(), span.data);
  return span;
}

bool graftFunctions(Build& kept, FunctionChange& c, std::string& why)
{
  size_t i = c.index;
  ParsedFile& file = *kept.parsed[i];
  GlobalScope& global = *kept.global;
  std::unordered_set<const Decl*> removed;
  std::unordered_set<Node*> dropped;
  for (auto& [f, container] : c.removed)
  {
    removed.insert(f);
    global.unindexFunction(f);
    forEachNode(f, [&](Node* n) { dropped.insert(n); });
  }
  for (auto& [v, container] : c.removedMembers)
  {
    removed.insert(v);
    global.unindexMember(v);
    forEachNode(v, [&](Node* n) { dropped.insert(n); });
  }
  for (auto& [v, container] : c.removedVariables)
  {
    if (global.declaredExtern(v))
      return why = "a variable taken out that its namespace declares with `extern` too", false;
    removed.insert(v);
    global.unindexMember(v); // (its namespace's scope: a namespace's variable is in it as a class's member is in its class's)
    forEachNode(v, [&](Node* n) { dropped.insert(n); });
  }
  for (auto& [cls, container] : c.removedClasses)
  {
    removed.insert(cls);
    global.unindexClass(cls);
    forEachNode(cls, [&](Node* n) { dropped.insert(n); });
  }
  for (auto& [e, container] : c.removedEnums)
  {
    removed.insert(e);
    global.unindexEnum(e);
    forEachNode(e, [&](Node* n) { dropped.insert(n); });
  }
  for (auto& [d, container] : c.removedAside)
  {
    removed.insert(d);
    global.unindexAside(d);
    forEachNode(d, [&](Node* n) { dropped.insert(n); });
  }
  for (auto& [ns, container] : c.removedNamespaces) // (what it declares is among the above; its scope: unindexNamespaces)
  {
    removed.insert(ns);
    dropped.insert(ns);
  }
  for (const FunctionChange::EnumEdit& edit : c.enumEdits)
    for (EnumeratorDecl* en : edit.removed)
    {
      global.unindexEnumerator(edit.enumeration, en);
      forEachNode(en, [&](Node* n) { dropped.insert(n); });
    }
  // The functions that keep their declaration and take another definition: as graftBodies has a changed body.
  std::unordered_set<const Decl*> stale;
  for (auto& [was, now] : c.bodies)
    dropReplaced(was, dropped, stale);
  if (!remapKeptFile(kept, file, c.map, dropped, stale, *c.parsed, why))
    return false;
  for (auto& [was, now] : c.bodies)
  {
    castsPutIn(*c.parsed, now.open, now.close, was.v ? was.v->parent : was.f, c.casts);
    if (was.v)
      graftInitializer(file, was.v, now.v);
    else
      graftDefinition(kept, file, was.f, now.f);
  }
  auto castsOf = [&](const Decl* d, Decl* container) { castsPutIn(*c.parsed, d->token, d->endToken, container, c.casts); };
  for (auto& [f, container] : c.added)
    castsOf(f, container);
  for (auto& [v, container] : c.addedMembers)
    castsOf(v, container);
  for (auto& [v, container] : c.addedVariables)
    castsOf(v, container);
  for (auto& [cls, container] : c.addedClasses)
    castsOf(cls, container);
  for (auto& [e, container] : c.addedEnums)
    castsOf(e, container);
  for (auto& [d, container] : c.addedAside)
    castsOf(d, container);
  for (const FunctionChange::EnumEdit& edit : c.enumEdits)
    for (const EnumeratorDecl* en : edit.added)
      castsOf(en, edit.enumeration);
  // The added declarations: the kept file's, in the kept namespaces and classes. So are those of the new parse's class or namespace around
  // one that the tree has under it: a function pointer type's parameters, the closure of a lambda in its initializer, and the function
  // that such a lambda's body belongs to (takeNode).
  std::unordered_map<Decl*, std::vector<Decl*>> into;
  auto addTo = [&](Decl* container, Decl* d)
  {
    const Decl* parsedIn = d->parent;
    forEachNode(d, [&](Node* n) { takeNode(n, file, parsedIn, container); });
    into[container].push_back(d);
  };
  for (auto& [ns, container] : c.addedNamespaces) // (in the index already, empty: incrementalBuild)
    into[container].push_back(ns);
  for (auto& [f, container] : c.added)
    addTo(container, f);
  for (auto& [v, container] : c.addedMembers)
    addTo(container, v);
  for (auto& [v, container] : c.addedVariables)
    addTo(container, v);
  for (auto& [cls, container] : c.addedClasses)
    addTo(container, cls);
  for (auto& [e, container] : c.addedEnums)
    addTo(container, e);
  for (auto& [d, container] : c.addedAside)
    addTo(container, d);
  // An edited enumeration's enumerators: the ones it keeps, then the new parse's after them.
  for (const FunctionChange::EnumEdit& edit : c.enumEdits)
  {
    EnumDecl* e = edit.enumeration;
    std::vector<Decl*> enumerators(e->enumerators.begin(), e->enumerators.begin() + edit.kept);
    for (EnumeratorDecl* en : edit.added)
    {
      const Decl* parsedIn = en->parent;
      forEachNode(en, [&](Node* n) { takeNode(n, file, parsedIn, e); });
      enumerators.push_back(en);
    }
    e->enumerators.count = uint32_t(enumerators.size());
    e->enumerators.data = static_cast<Decl**>(file.arena.allocate(sizeof(Decl*) * std::max<size_t>(1, enumerators.size()), alignof(Decl*)));
    std::copy(enumerators.begin(), enumerators.end(), e->enumerators.data);
  }
  std::unordered_set<Decl*> touched;
  for (auto& [f, container] : c.removed)
    touched.insert(container);
  for (auto& [v, container] : c.removedMembers)
    touched.insert(container);
  for (auto& [v, container] : c.removedVariables)
    touched.insert(container);
  for (auto& [cls, container] : c.removedClasses)
    touched.insert(container);
  for (auto& [e, container] : c.removedEnums)
    touched.insert(container);
  for (auto& [d, container] : c.removedAside)
    touched.insert(container);
  for (auto& [ns, container] : c.removedNamespaces)
    touched.insert(container);
  for (auto& [container, list] : into)
    touched.insert(container);
  for (Decl* container : touched)
  {
    const std::vector<Decl*>& in = into[container];
    if (!container)
      file.decls = withFunctions(file.decls, removed, in, file.arena);
    else if (container->kind == NodeKind::NamespaceDecl)
      static_cast<NamespaceDecl*>(container)->decls = withFunctions(static_cast<NamespaceDecl*>(container)->decls, removed, in, file.arena);
    else if (container->kind == NodeKind::ClassDecl)
      static_cast<ClassDecl*>(container)->members = withFunctions(static_cast<ClassDecl*>(container)->members, removed, in, file.arena,
                                                                  static_cast<ClassDecl*>(container));
    else if (container->kind == NodeKind::EnumDecl)
      static_cast<EnumDecl*>(container)->members = withFunctions(static_cast<EnumDecl*>(container)->members, removed, in, file.arena);
  }
  // The members of the classes the edit keeps, beside the new parse's: each has its label's access now (`private:` put in before it).
  for (auto& [cls, now] : c.classes)
  {
    if (cls->members.size() != now->members.size())
      return why = "a kept class's members are not the new version's", false;
    auto accessIn = [](const ClassDecl* in, const Decl* m)
    {
      return m->access != Access::Default ? m->access : in->keyword == Kw::class_ ? Access::Private : Access::Public;
    };
    for (size_t k = 0; k < cls->members.size(); ++k)
    {
      Decl *m = cls->members[k], *fresh = now->members[k];
      if (m == fresh || !m || !fresh)
        continue; // (one the edit put in)
      if (m->kind != fresh->kind || m->token != fresh->token)
        return why = "a kept class's members are not the new version's", false;
      const bool other = accessIn(cls, m) != accessIn(now, fresh) || m->labelAudience != fresh->labelAudience || m->audienceList != fresh->audienceList;
      m->access = fresh->access;
      m->labelAudience = fresh->labelAudience;
      m->audienceList = fresh->audienceList;
      if (other)
        c.accessChanged.push_back({m, cls});
    }
  }
  kept.files[i].text = std::move(c.text);
  kept.lexed[i].tokens = std::move(c.tokens);
  kept.lexed[i].lineCount = c.lexed.lineCount;
  kept.lexed[i].errorCount = c.lexed.errorCount;
  file.text = kept.files[i].text;
  file.tokens = &kept.lexed[i].tokens;
  file.declCount = c.parsed->declCount;
  file.functionBodies = c.parsed->functionBodies;
  file.droppedTokens = c.parsed->droppedTokens; // (the language server's inactive code, by the new tokens)
  file.testSuites = c.parsed->testSuites;
  file.structRule = c.parsed->structRule; // (by the new tokens; the walk reports them)
  file.kppWords = c.parsed->kppWords;
  file.hasTestCode = c.parsed->hasTestCode;
  file.programMainOffset = c.parsed->programMainOffset;
  file.nodeCount = c.parsed->nodeCount;
  file.arenaBytesReported = c.parsed->arena.bytesAllocated();
  kept.grafts.push_back(std::move(c.parsed));
  moveStatisticsPlaces(kept, i, c.map);
  return true;
}

bool indexGrafted(Build& kept, std::deque<FunctionChange>& edits, std::string& why)
{
  GlobalScope& global = *kept.global;
  std::vector<VariableDecl*> members; // (a namespace's variables too: each in its container's scope)
  std::vector<Decl*> aside;
  std::vector<EnumDecl*> enums;
  std::vector<ClassDecl*> classes;
  std::vector<FunctionDecl*> functions;
  for (const FunctionChange& c : edits)
  {
    for (auto& [v, container] : c.addedMembers)
      members.push_back(v);
    for (auto& [v, container] : c.addedVariables)
      members.push_back(v);
    for (auto& [d, container] : c.addedAside)
      aside.push_back(d);
    for (auto& [e, container] : c.addedEnums)
      enums.push_back(e);
    for (auto& [cls, container] : c.addedClasses)
      classes.push_back(cls);
    for (auto& [f, container] : c.added)
      functions.push_back(f);
  }
  // Until 2026-12-30 each file's were indexed as it was grafted: `template<Kind K> i32 level()` put in one file and `enum class Kind`
  // in one after it made K a type there, and a definition outside its class found no class that a later file's edit put in.
  global.indexMembers(members);
  for (const FunctionChange& c : edits)
    for (auto& [v, container] : c.addedVariables)
      if (global.declaredExtern(v))
        return why = kept.files[c.index].path.string() + ": an added variable that its namespace declares with `extern` too", false;
  global.indexAside(aside);
  for (const FunctionChange& c : edits)
    for (const FunctionChange::EnumEdit& edit : c.enumEdits)
      global.indexEnumerators(edit.enumeration, edit.added);
  if (!enums.empty() && !global.indexEnums(enums))
    return why = "an added enumeration needs the whole index (an out-of-line definition to attach, an object declaration)", false;
  if (!classes.empty() && !global.indexClasses(classes))
    return why = "an added class needs the whole index (an out-of-line definition to attach, an object declaration)", false;
  if (!global.indexFunctions(functions))
    return why = "an added function needs the whole index (a definition matching no declaration, an object declaration)", false;
  return true;
}

// Whether nothing else in its namespace or class has the name of a class, an enumeration or an alias that the edits put in: nothing the
// kept program holds there but what the edits take out, in whichever file, and nothing else they put in. (Until 2026-12-30 each file's
// edit was looked at by itself: a class moved from one file to another in one edit was a build from scratch, "an added class's name is
// declared elsewhere in its namespace too".)
static bool namesPutInStand(const Build& kept, const std::deque<FunctionChange>& edits, std::string& why)
{
  std::unordered_set<const Decl*> removed;
  for (const FunctionChange& c : edits)
  {
    for (auto& [cls, container] : c.removedClasses)
      removed.insert(cls);
    for (auto& [e, container] : c.removedEnums)
      removed.insert(e);
    for (auto& [d, container] : c.removedAside)
      removed.insert(d);
  }
  std::set<std::pair<const Scope*, uint32_t>> putIn;
  for (const FunctionChange& c : edits)
    for (const FunctionChange::AddedName& n : c.addedNames)
      if (!kept.global->declaredOnlyBy(n.container, n.name, removed) || !putIn.insert({kept.global->scopeOfNames(n.container), n.name}).second)
        return why = kept.files[c.index].path.string() + ": " + n.elsewhere, false;
  return true;
}

// Whether what is defined outside the classes taken out goes with them, in whichever file it is: a definition of one of their functions or static
// members that stays is an error, which a build from scratch says.
static bool definitionsGoToo(const Build& kept, const std::deque<FunctionChange>& edits, std::string& why)
{
  std::unordered_set<const Decl*> removed;
  for (const FunctionChange& c : edits)
    for (auto& [f, container] : c.removed)
      removed.insert(f);
  bool stays = false;
  auto look = [&](const Decl* type)
  {
    for (const FunctionDecl* f : kept.global->outOfLineDefinitions(type))
      stays = stays || !removed.count(f);
  };
  for (const FunctionChange& c : edits)
    for (auto& [cls, container] : c.removedClasses)
    {
      look(cls);
      forEachMember(cls, [&](Decl* m)
      {
        if (m->kind == NodeKind::ClassDecl || m->kind == NodeKind::EnumDecl)
          look(m);
        else if (m->kind == NodeKind::VariableDecl && (m->flags & DF_Static))
          stays = stays || kept.global->definitionOf(m) != m;
      });
      if (stays)
        return why = kept.files[c.index].path.string() + ": a class taken out has a function or a static member that is defined outside it", false;
    }
  return true;
}

// Whether what keeps a changed file from being followed is that its new text (as bodiesOnly parsed it) has errors, where the
// kept text has none but in its functions' bodies: the build of it stops before codegen.
static bool brokenNow(const Build& kept, const ChangedFile& c)
{
  if (!c.parsed || c.parsed->diagnostics.empty())
    return false;
  const ParsedFile& old = *kept.parsed[c.index];
  if (old.diagnostics.empty())
    return true;
  std::vector<Body> bodies;
  if (!collectBodies(old.decls, kept.lexed[c.index].tokens, false, bodies))
    return false;
  std::sort(bodies.begin(), bodies.end(), [](const Body& a, const Body& b) { return a.open < b.open; });
  return errorsInBodies(old, bodies);
}

// Why codegen's kept session cannot go on from module k's object: "" when the object is there as the last build left it.
static std::string objectGone(const Build& kept, size_t k)
{
  std::error_code ec;
  std::string base = kept.options.exe + "." + std::to_string(k);
  // (one no build assembled yet has none, or another build's: an edit piece added by a build with codegen's errors, or by one that stopped
  // at the checker's errors before compiling what it assembled, and every one after such a build in full, which the next build assembles:
  // runCodegen. Until 2026-12-30 the edit pieces alone: where a server's first build had an error, the build that corrected it generated
  // all code again, "module 0's object is missing"; spec kpp/server_first_build_with_an_error_keeps_its_code)
  if (kept.moduleBytes[k] == 0 || kept.options.check)
    return "";
  // Written since by another build of the same outputs (another server: Visual Studio's and a
  // terminal's): its objects hold that build's program, never this one's (2026-11-04: a build
  // after the other server's linked the other's code, silently).
  if (!kept.options.exe.empty() && leftAsKept(base + ".o") && leftAsKept(base + ".hash"))
    return "";
  if (kept.options.exe.empty() || !std::filesystem::exists(base + ".o", ec) || !std::filesystem::exists(base + ".hash", ec))
    return "module " + std::to_string(k) + "'s object is missing";
  return "module " + std::to_string(k) + "'s object was written by another build";
}

// A file is its place in the sorted list of the program's files (ParsedFile::index), and the kept build's lists of what it has of
// each are in that order. Until 2026-12-30 a file that joined the program or left it, whose place moves the ones after it, was a build
// from scratch. Now one that joined is put into the lists empty (joinFiles), as if the kept program had held an empty file there, and
// its text is an edit of that; one that left is edited to an empty text, and what is empty then goes out of the lists (takeFilesOut).
constexpr size_t noFile = size_t(-1);

// The kept build's files by their places in its lists, each parse at its tokens and its text there, after the lists changed.
static void placeFiles(Build& kept)
{
  for (size_t i = 0; i < kept.parsed.size(); ++i)
  {
    kept.parsed[i]->index = uint32_t(i);
    kept.parsed[i]->tokens = &kept.lexed[i].tokens;
    kept.parsed[i]->text = kept.files[i].text;
  }
}

// Takes the files at the places `out` marks out of the kept build's lists. Gives their parses back.
static std::vector<std::unique_ptr<ParsedFile>> takeFilesOut(Build& kept, const std::vector<uint8_t>& out)
{
  std::vector<std::unique_ptr<ParsedFile>> taken;
  for (size_t i = 0; i < out.size(); ++i)
    if (out[i])
      taken.push_back(std::move(kept.parsed[i]));
  auto takeOut = [&](auto& list) // (fileLibrary and packages have the program's files alone, lambdaTags one more)
  {
    size_t to = 0;
    for (size_t i = 0; i < list.size(); ++i)
      if (i >= out.size() || !out[i])
      {
        if (to != i)
          list[to] = std::move(list[i]);
        ++to;
      }
    list.erase(list.begin() + ptrdiff_t(to), list.end());
  };
  takeOut(kept.files);
  takeOut(kept.lexed);
  takeOut(kept.parsed);
  takeOut(kept.stats);
  takeOut(kept.fileLibrary);
  takeOut(kept.lambdaTags);
  takeOut(kept.packages);
  placeFiles(kept);
  return taken;
}

// Where a file is in the kept build's lists, and which of the request's files it is: noFile for one that joined, or that left.
struct FilePlace
{
  size_t kept, now;
};

// Puts the files that joined into the kept build's lists, each empty and at its place in `places` (all the files there will be).
static void joinFiles(Build& kept, const Build& now, const std::vector<FilePlace>& places)
{
  const size_t before = kept.files.size();
  auto join = [&](auto& list, auto made)
  {
    std::remove_reference_t<decltype(list)> joined;
    joined.reserve(places.size() + 1);
    for (const FilePlace& p : places)
      if (p.kept == noFile)
        joined.push_back(made(p.now));
      else if (p.kept < list.size())
        joined.push_back(std::move(list[p.kept]));
    for (size_t i = before; i < list.size(); ++i)
      joined.push_back(std::move(list[i]));
    list = std::move(joined);
  };
  join(kept.files, [&](size_t i) { return SourceFile{now.files[i].path, std::string()}; });
  join(kept.lexed, [&](size_t) { return lex(std::string(), *kept.symbols); });
  join(kept.parsed, [&](size_t i) { return newParsedFile(now, i, kept.options, *kept.symbols); });
  join(kept.stats, [&](size_t)
  {
    ResolveStats s;
    s.collectWhy = kept.options.showWhy > 0;
    return s;
  });
  join(kept.fileLibrary, [&](size_t i) { return now.fileLibrary[i]; });
  join(kept.lambdaTags, [&](size_t i) { return now.lambdaTags[i]; });
  join(kept.packages, [&](size_t i) { return now.packages[i]; });
  placeFiles(kept);
  for (size_t k = 0; k < places.size(); ++k)
    if (places[k].kept == noFile)
    {
      ParsedFile& file = *kept.parsed[k];
      kept.stats[k].file = &file;
      parseFile(kept.lexed[k].tokens, kept.files[k].text, *kept.symbols, file, dialectOfPath(file.path), &kept.options.configValues);
    }
}

bool incrementalBuild(Build& kept, Build& now, std::vector<size_t>& keptAt, double collectTime, bool headersSame, bool& keptChanged,
                      bool& textBroken)
{
  using Clock = std::chrono::steady_clock;
  const std::vector<SourceFile>& files = now.files;
  keptChanged = textBroken = false;
  std::string why;
  if (!kept.keepable)
    return false;
  // (each a build from scratch that the log says the cause of, as the reasons below; until 2026-12-12 these said nothing)
  if (!headersSame)
  {
    logBuildNote("not incremental: a C header the program imports changed");
    return false;
  }
  if (kept.global && (kept.global->anyClassAsksItself() || kept.global->anyBaseQuestionLeft()))
  {
    logBuildNote("not incremental: the base clause of a class asks about the class itself");
    return false;
  }
  size_t sources = 0; // the kept files without the C import, which the request's files have not yet
  for (const auto& p : kept.parsed)
    sources += !p->isImported;
  auto textKept = [&](size_t i) { return i < now.textsKept.size() && now.textsKept[i]; };
  // The kept files and the request's side by side, the ones that joined the program or left it among them. After the program's own
  // come the driver's (`<config>`, the test runner's, the coverage runtime), the same ones in every build of one command line, and the
  // C import, last.
  const size_t ownKept = kept.stamps.size(), ownNow = keptAt.size();
  std::vector<FilePlace> places;
  places.reserve(kept.files.size() + 1);
  size_t joined = 0, left = 0;
  {
    std::string moved; // (why the kept lists cannot take in what joined or left)
    auto pathOf = [](const SourceFile& file) { return file.path.string(); };
    if (files.size() - ownNow != sources - ownKept)
      moved = "the driver's own files are others";
    auto leaves = [&](size_t k)
    {
      ++left;
      if (kept.files[k].path.extension() != ".kpp" && moved.empty())
        moved = pathOf(kept.files[k]) + " left the program, which is no .kpp file";
      places.push_back({k, noFile});
    };
    size_t next = 0;
    for (size_t i = 0; i < files.size() && moved.empty(); ++i)
    {
      const size_t k = i < ownNow ? keptAt[i] : ownKept + (i - ownNow);
      if (k == noFile)
      {
        ++joined;
        if (files[i].path.extension() != ".kpp")
          moved = pathOf(files[i]) + " joined the program, which is no .kpp file";
        places.push_back({noFile, i});
        continue;
      }
      if (k < next)
      {
        moved = pathOf(files[i]) + " is in another place among the program's files";
        break;
      }
      for (; next < k; ++next)
        leaves(next);
      if (i >= ownNow && files[i].path != kept.files[k].path)
        moved = "the driver's own files are others";
      places.push_back({next++, i});
    }
    for (; next < sources && moved.empty(); ++next)
      leaves(next);
    // (its lambdas' names are of it: two files' names of one hash, of which the first in the list has it)
    for (const FilePlace& p : places)
      if ((joined || left) && moved.empty() && p.kept != noFile && p.now != noFile && now.lambdaTags[p.now] != kept.lambdaTags[p.kept])
        moved = pathOf(files[p.now]) + " names its lambdas by another number";
    if ((joined || left) && moved.empty() && now.lambdaTags.back() != kept.lambdaTags.back())
      moved = "the C import names its declarations by another number";
    if ((joined || left) && moved.empty() && kept.options.coverage)
      moved = "--coverage numbers the files";
    if (!moved.empty())
    {
      logBuildNote("not incremental: a source file was added or taken out (" + std::to_string(files.size()) + " files, " +
                   std::to_string(sources) + " before): " + moved);
      return false;
    }
    for (size_t k = sources; k < kept.files.size(); ++k)
      places.push_back({k, noFile});
  }
  // (a build that ends before it changed the kept program takes them out again: that one is as it was, for the next)
  struct Joined
  {
    ~Joined()
    {
      if (kept)
        takeFilesOut(*kept, places);
    }
    Build* kept = nullptr;
    std::vector<uint8_t> places;
  } empty;
  if (joined)
  {
    joinFiles(kept, now, places);
    empty.kept = &kept;
    for (const FilePlace& p : places)
      empty.places.push_back(p.kept == noFile);
  }
  auto start = Clock::now();
  // (Deques: each one's parse points at its own tokens and text, ParsedFile::tokens and ::text, so a file's must stay where
  // it is while the next ones are added. In vectors each growth moved them, and the parses of every file but the last read
  // freed memory where remapKeptFile maps their lines: with several files edited at once their lines stayed as they were,
  // "--verify-incremental: ... what it wrote differs", and with 16, F's crash in remapKeptFile, 2026-11-12.)
  std::deque<ChangedFile> changed;         // bodies only (3b)
  std::deque<FunctionChange> functionEdits; // whole functions (step 4)
  const std::string noText; // (of a file that left)
  for (size_t k = 0; k < places.size(); ++k)
    if (const size_t i = places[k].now; k < sources + joined && (i == noFile || !textKept(i)) && (i == noFile ? noText : files[i].text) != kept.files[k].text)
    {
      const std::string& text = i == noFile ? noText : files[i].text;
      // A config:: value changed (a default declared in source: design.md, "config:: defaults in
      // source"): every file's parse-time choices read it.
      if (kept.files[k].path == "<config>")
      {
        logBuildNote("not incremental: <config>: a config:: value changed");
        return false;
      }
      changed.emplace_back();
      if (bodiesOnly(kept, k, text, changed.back(), why))
        continue;
      textBroken = brokenNow(kept, changed.back());
      // (Another build's objects are seen now or never: the build of this text leaves none of its own, and what is there after
      // it is taken for what this server's builds left.)
      for (size_t m = 0; textBroken && m < kept.moduleBytes.size(); ++m)
        textBroken = objectGone(kept, m).empty();
      changed.pop_back();
      std::string bodiesWhy = why;
      functionEdits.emplace_back();
      if (!functionsOnly(kept, k, text, functionEdits.back(), why))
      {
        logBuildNote("not incremental: " + kept.files[k].path.string() + (places[k].kept == noFile ? " (joined)" : i == noFile ? " (left)" : "") + ": " +
                     bodiesWhy + "; " + why);
        return false;
      }
    }
  // A variable's name declared elsewhere in its namespace, by an `extern` declaration or by the constant written alike in another file, is
  // one variable with that: which of them defines it is left to a whole index. (Asked of all files' edits together, as one may take the
  // constant out of a file and put it into another. One private to its file is another variable than theirs.)
  {
    std::unordered_set<const Decl*> takenOut;
    for (const FunctionChange& c : functionEdits)
      for (const auto& [v, container] : c.removedVariables)
        takenOut.insert(v);
    std::set<std::pair<const Scope*, uint32_t>> putIn;
    for (const FunctionChange& c : functionEdits)
    {
      auto alone = [&](const VariableDecl* v, const Decl* container)
      { return v->filePrivate || v->name.empty() || kept.global->declaredOnlyBy(container, v->name.last().symbol, takenOut); };
      bool elsewhere = false;
      for (const auto& [v, container] : c.removedVariables)
        elsewhere = elsewhere || !alone(v, container);
      for (const auto& [v, container] : c.addedVariables)
        elsewhere = elsewhere || !alone(v, container) ||
                    (!v->filePrivate && !v->name.empty() && !putIn.insert({container ? container->ownScope : nullptr, v->name.last().symbol}).second);
      if (elsewhere)
      {
        logBuildNote("not incremental: " + files[c.index].path.string() + ": an added or removed variable's name is declared elsewhere in its namespace too");
        return false;
      }
    }
  }
  // The declaration of a class's or an enumeration's function taken out while its definition outside stays, in whichever file: a build
  // from scratch reports it. Until 2026-12-25 it was asked of classes alone, so that the program was built without a message once an
  // enumeration's declaration was gone or had another type of parameter, and of each file by itself: a declaration and its definition taken
  // out together, each in a file of its own, was a build from scratch (spec
  // kpp/server_enumeration_s_function_defined_outside_needs_its_declaration).
  {
    std::unordered_set<const Decl*> takenOut;
    for (const FunctionChange& c : functionEdits)
      for (const auto& [f, container] : c.removed)
        takenOut.insert(f);
    for (const FunctionChange& c : functionEdits)
      for (const auto& [f, container] : c.removed)
        if (!f->body && container && (container->kind == NodeKind::ClassDecl || container->kind == NodeKind::EnumDecl))
          if (Decl* def = kept.global->definitionOf(f); def && def != f && !takenOut.count(def))
          {
            logBuildNote("not incremental: " + files[c.index].path.string() + ": a declaration removed whose definition stays");
            return false;
          }
  }
  double parseTime = seconds(Clock::now() - start);
  keptChanged = true;
  kept.global->beginEdit();
  empty.kept = nullptr;
  // The files that joined stay in the kept build's lists from here on, also when this build ends below and is one from scratch, which
  // takes the texts it did not read from there. (Until 2026-12-30 by their places before: each file after one that joined had the text
  // of the file before it, "'Block' is declared here and at block.kpp".)
  for (size_t k = 0; k < places.size(); ++k)
    if (places[k].now < ownNow)
      keptAt[places[k].now] = k;
  for (size_t k = 0; k < places.size(); ++k)
    if (places[k].kept == noFile)
      kept.global->indexFile(*kept.parsed[k]);
  kept.filesMoved = kept.filesMoved || joined || left; // (codegen's kept session hears of them with the next code it makes: runCodegen)
  // The last build generated no code (parse errors, a clash): what it changed, codegen's kept
  // session has not seen, and this build emits it too. What codegen cannot take as changed bodies
  // and globals (functions added or removed, layouts, instances), or could not follow then, makes
  // it run in full.
  std::vector<FunctionDecl*> carriedBodies, carriedMovedLines, carriedReplaced;
  std::vector<MovedPositions> carriedPositions;
  std::vector<const Decl*> carriedGlobals, carriedLambdas;
  std::vector<const Ty*> carriedDropped; // (the types it dropped: their names and layouts are still codegen's)
  bool carriedInFull = false;
  if (kept.codegenBehind)
  {
    carriedBodies = kept.changedBodies;
    carriedMovedLines = kept.movedLines;
    carriedPositions = kept.movedPositions;
    carriedReplaced = kept.replacedBodies;
    carriedLambdas = kept.replacedLambdas;
    carriedGlobals = kept.changedGlobals;
    carriedDropped = kept.droppedClasses;
    carriedInFull = !kept.rebuildCodegen || !kept.addedFunctions.empty() || !kept.removedFunctions.empty() || !kept.removedGlobals.empty() ||
                    !kept.addedGlobals.empty() || !kept.changedLayouts.empty() || !kept.readingLayouts.empty() || !kept.instancesOf.empty() ||
                    !kept.changedEnums.empty() || !kept.renamedFunctions.empty() ||
                    kept.positionalCodegenInFull;
  }
  kept.changedBodies.clear();
  kept.movedLines.clear();
  kept.lineMaps.clear();
  kept.movedPositions.clear();
  const bool behind = kept.codegenBehind; // (the kept objects are older than the last build: its lines moved too)
  kept.replacedBodies.clear();
  kept.replacedLambdas.clear();
  kept.addedFunctions.clear();
  kept.removedFunctions.clear();
  kept.renamedFunctions.clear();
  kept.changedLayouts.clear();
  kept.readingLayouts.clear();
  kept.instancesOf.clear();
  kept.changedGlobals.clear();
  kept.removedGlobals.clear();
  kept.addedGlobals.clear();
  kept.changedEnums.clear();
  kept.droppedClasses.clear();
  kept.positionalCodegenInFull = false;
  kept.closureInstancesGone = false;
  kept.oldCopies.clear();
  bool codegenCanFollow = true; // what changed is functions' code only (rebuildLLVM's input)
  std::string codegenInFullBecause; // the first reason it is not (the server's log names it)
  size_t codegenInFullOthers = 0;   // and how many more there are
  auto inFull = [&](std::string why)
  {
    if (codegenCanFollow)
      codegenInFullBecause = std::move(why);
    else
      ++codegenInFullOthers;
    codegenCanFollow = false;
  };
  auto initializerOf = [&](const Decl* d)
  {
    // (a using-declaration at a file's top level has no parent: until 2026-12-12 the server crashed naming it)
    std::string what = d->kind == NodeKind::StaticAssertDecl ? std::string("a static_assert")
                       : d->kind == NodeKind::ExplicitInstantiationDecl ? std::string("an explicit instantiation")
                       : d->kind == NodeKind::UsingNameDecl && !d->parent ? std::string("a using-declaration")
                       : d->kind == NodeKind::UsingNameDecl ? "a using-declaration in " + kept.global->writtenName(d->parent)
                       : d->kind == NodeKind::VariableDecl  ? "the initializer of " + kept.global->writtenName(const_cast<Decl*>(d))
                                                            : "the walk of " + kept.global->writtenName(const_cast<Decl*>(d));
    return what + " (" + (d->file ? std::filesystem::path(d->file->path).filename().string() : std::string("?")) + ")";
  };
  std::vector<FunctionDecl*> templateBodies; // changed bodies of templates: their instances are checked again
  // Changed bodies the evaluator may have run: what it ran them for is checked again. A constexpr one, and
  // every template's: kpp's evaluator runs any function, a template's instance from a copy the
  // template's record makes anew (recheckInstancesOf), and a walk that ran it (a constant, a
  // static_assert in another file) kept the old body's answer (K, 2026-11-07: a stdlib Vector::insert
  // edit kept a constant's error). A plain function's copies are found below (withBodyCopies).
  // And the constants whose initializers changed: what the evaluator read of them is found as a run of a body is.
  std::vector<const Decl*> constantBodies;
  std::vector<FunctionDecl*> plainBodies; // changed bodies of the others: for withBodyCopies
  // Variables whose initializers changed (a namespace's, a class's static one: collectBodies): each emitted again, its
  // readers found by its name and by what the evaluator read, its type compared after the walks.
  std::vector<const Decl*> changedInitializers;
  auto bodyChanged = [&](const Body& b)
  {
    kept.changedBodies.push_back(b.f);
    kept.replacedBodies.push_back(b.f);
    (b.templated ? templateBodies : plainBodies).push_back(b.f);
    if (b.constant || b.templated)
      constantBodies.push_back(b.f);
  };
  for (size_t n = 0; n < changed.size(); ++n)
  {
    if (!graftBodies(kept, changed[n], why))
    {
      logBuildNote("not incremental: " + kept.files[changed[n].index].path.string() + ": " + why);
      return false;
    }
    for (size_t k : changed[n].changed)
      if (VariableDecl* v = changed[n].oldBodies[k].v)
        changedInitializers.push_back(v);
      else
        bodyChanged(changed[n].oldBodies[k]);
  }
  for (const FunctionChange& c : functionEdits) // (grafted below, with what else changed in their files)
    for (const auto& [was, now] : c.bodies)
      if (was.v)
        changedInitializers.push_back(was.v);
      else
        bodyChanged(was);
  // A changed function that is no template but has a copy of its body in an instance record: the
  // evaluator ran it from that copy (a constexpr one or not: a static_assert, --run-build) or its
  // `auto` return was typed before its file's walk. The copy is made anew, and what the evaluator
  // ran it for is found, as for a constexpr one (it was kept, the old body's answer: silently).
  for (FunctionDecl* f : kept.global->withBodyCopies(plainBodies))
  {
    templateBodies.push_back(f);
    if (std::find(constantBodies.begin(), constantBodies.end(), f) == constantBodies.end())
      constantBodies.push_back(f);
  }
  // And one the evaluator ran from its own body (an enum's method), of which no copy says so: what it ran it for is found.
  for (FunctionDecl* f : kept.global->ranFromOwnBodies(plainBodies))
    if (std::find(constantBodies.begin(), constantBodies.end(), f) == constantBodies.end())
      constantBodies.push_back(f);
  GlobalScope& global = *kept.global;
  GlobalScope::recordDependencies(true);
  start = Clock::now();
  // The files to walk again: the changed ones, and (whole functions changed) every file a walk
  // of which read one of the functions' names or the declared type of a removed one.
  std::set<size_t> rewalk;
  for (const ChangedFile& c : changed)
    rewalk.insert(c.index);
  std::set<size_t> wholeFiles; // (those of them walked whole whatever changed in them: a declaration's edit, a read change)
  std::vector<GlobalScope::ChangedName> names;
  std::vector<const Decl*> gone;
  std::vector<const void*> readingInstances; // instances that read a changed name, type or body: checked again
  std::vector<const Decl*> typedByWalk;      // reading walks' declarations whose type the walk gives: compared after it
  // The functions whose declared types read a change (a class added nearer than the typedef a parameter's type names), each with
  // the type it had: compared after the walks.
  std::vector<std::pair<const Decl*, const Ty*>> retyped;
  std::vector<const ClassDecl*> specializationsReading; // class templates' specializations whose own walks read a change
  size_t entriesBefore = global.entryCount(), scopesBefore = global.scopeCount();
  // A changed initializer: its variable's name is what readers named, its value what the evaluator read (through a pointer
  // to it, not named: a run of its initializer, Impl::readInitializer). The copies of the old initializer it read go; its type,
  // which the initializer does not give (initializerEligible), is compared after the walks all the same (a class template's
  // arguments deduced from it).
  if (!changedInitializers.empty())
  {
    if (!global.writtenOnce(changedInitializers, why) || !global.takeOutInitializerCopies(changedInitializers, why))
    {
      logBuildNote("not incremental: " + why);
      return false;
    }
    for (const Decl* d : changedInitializers)
    {
      auto* v = static_cast<const VariableDecl*>(d);
      if (v->name.parts.size() > 1 && !global.memberDefinedBy(v))
      {
        logBuildNote("not incremental: an edited initializer's variable is no data member that its class declares");
        return false;
      }
      names.push_back(global.changedNameOf(v));
      constantBodies.push_back(v);
      typedByWalk.push_back(v);
      kept.changedGlobals.push_back(v); // (its constructor or its data emitted again, and what read its value: rebuildLLVM)
    }
  }
  // What the walks and declared types of the declarations taken out asked for, by file: with what the file's old walks asked
  // for, the instances to take out when nothing asks for them now (the instance a removed fixture test's function asked for,
  // __kppRunFixture<its class>, which until 2026-11-27 stayed in the server's index, counted in its report).
  std::map<size_t, std::vector<const void*>> removedUses;
  // And those made of the functions taken out: a template's instances, and the copies of a function's body that a constant's
  // evaluation ran. Until 2026-12-22 a copy that codegen's evaluation of a global had asked for stayed, as no unit had asked
  // for it: `Money kept;` ran the constructor `Money(i32 whole = 4)`, the next edit took it out, and the one after it was a
  // build from scratch ("a kept node's token has no place in the new version"; spec
  // kpp/server_constructor_added_and_changed_is_incremental).
  std::vector<const void*> madeOfTaken;
  // An override taken out or added (plainOverride): its class's tables change, which its layout made again makes anew in
  // codegen, with the tables of every class holding it (one derived from it), and so does what the evaluator dispatched to the
  // functions it overrides, or to it: those are found as an edited body's runs are (constantBodies), and codegen emits them
  // again, with what inlined or folded them and the constants that ran them (overriddenBodies, taken as changed bodies once
  // the edited names' readers are found: a call through a table reads no body). (Until 2026-12-14 any override added or
  // taken out was a build from scratch: the game's Inserter given an override of updateConnections, 31 s, now 3.4 s.)
  std::vector<FunctionDecl*> overriddenBodies;
  std::unordered_set<const Decl*> editedFunctions; // (a class polymorphic by these alone: virtualIntroduced)
  // The enumerations whose enumerators an edit changed (plainEnum), with the classes whose member lists changed: what read their
  // lists by position is found (USE_ClassMembers, enumeratorsRead).
  std::vector<const Decl*> memberLists;
  std::unordered_set<const Decl*> editedEnums; // (those enumerations: their own walks are what codegen makes again, changedEnums)
  std::vector<FunctionDecl*> editedEnumMethods; // (their methods, emitted again as overriddenBodies are: their bodies are as they were)
  auto enumeratorsChanged = [&](EnumDecl* e, bool countChanged)
  {
    memberLists.push_back(e);
    // E::values, whose declared type is `E[count]`, and E::count when the edit changes it: a function's read of it is no read
    // of the list (the walk does not evaluate it), which codegen folds to the number, so its readers are found as its
    // declared type's and emitted again. Until 2026-12-18 they were not: `i32 sum() { return i32(Color::count); }` in a file the
    // edit left kept the old number, silently (kpp/server_enumerator_count_read_by_a_function_of_another_file_is_emitted_again).
    for (Decl* m : e->members)
      if (m->kind == NodeKind::VariableDecl && (static_cast<VariableDecl*>(m)->builtin == BUILTIN_EnumValues ||
                                                (static_cast<VariableDecl*>(m)->builtin == BUILTIN_EnumCount && countChanged)))
        gone.push_back(m);
    // What codegen generated for it holds its enumerators: made again (rebuildLLVM), what read its list or its enumerators
    // emitted again with the readers the walks find (below).
    if (editedEnums.insert(e).second)
      kept.changedEnums.push_back(e);
  };
  for (FunctionChange& c : functionEdits)
  {
    for (auto& [f, container] : c.removed)
      editedFunctions.insert(f);
    for (auto& [f, container] : c.added)
      editedFunctions.insert(f);
  }
  auto followOverride = [&](FunctionDecl* f, bool takenOut)
  {
    // A virtual function its class introduces (`virtual`, no `override`) in a class polymorphic before the edit and after
    // it: a slot of its own among the class's, which moves the slots after it, in the class's table and in the table of
    // every class derived from it; their layouts, made again with the class's, make their tables anew, and the calls through
    // them are emitted again with the layouts they used. What it overrides is nothing (else it is an error, a build from
    // scratch's to report); one taken out, what the evaluator ran of it goes as an edited body's runs do.
    if ((f->flags & DF_Virtual) && !(f->flags & DF_Override) && f->name.parts.size() == 1)
    {
      ClassDecl* owner = nullptr;
      if (!global.virtualIntroduced(f, editedFunctions, owner, why))
        return false;
      kept.changedLayouts.push_back(owner);
      if (takenOut && std::find(constantBodies.begin(), constantBodies.end(), f) == constantBodies.end())
        constantBodies.push_back(f);
      return true;
    }
    // (a definition outside its class taken out: plainOverride; one added is a plain function, its declaration the override)
    if (!(f->flags & DF_Override) && !(takenOut && (f->flags & DF_Virtual) && f->name.parts.size() > 1))
      return true;
    std::vector<FunctionDecl*> overridden;
    ClassDecl* owner = nullptr;
    if (!global.overriddenFunctions(f, owner, overridden, why))
      return false;
    kept.changedLayouts.push_back(owner);
    if (takenOut)
      overridden.push_back(f);
    for (FunctionDecl* o : overridden)
    {
      if (std::find(constantBodies.begin(), constantBodies.end(), o) == constantBodies.end())
        constantBodies.push_back(o);
      Decl* def = o == f ? nullptr : global.definitionOf(o);
      if (def && def->kind == NodeKind::FunctionDecl && static_cast<FunctionDecl*>(def)->body)
        overriddenBodies.push_back(static_cast<FunctionDecl*>(def));
    }
    return true;
  };
  const bool suitesEdited = std::any_of(functionEdits.begin(), functionEdits.end(), [&](const FunctionChange& c)
                                        { return !c.parsed->testSuites.empty() || !kept.parsed[c.index]->testSuites.empty(); });
  // The blocks of namespaces put in are indexed first, each empty, as what the edits put in there is looked up in their scopes. A
  // namespace that none opened before, or none does after the edit, is a name that is another now.
  std::vector<uint32_t> namespaceNames;
  {
    std::vector<NamespaceDecl*> blocks;
    for (FunctionChange& c : functionEdits)
      for (auto& [ns, container] : c.addedNamespaces)
      {
        ns->file = kept.parsed[c.index].get();
        ns->parent = container;
        ns->decls = {};
        blocks.push_back(ns);
      }
    global.indexNamespaces(blocks, namespaceNames);
  }
  if (!namesPutInStand(kept, functionEdits, why) || !definitionsGoToo(kept, functionEdits, why))
  {
    logBuildNote("not incremental: " + why);
    return false;
  }
  // Each reads the classes as the edit leaves them, whichever file holds a base: a function taken out before any file is
  // grafted (its class and its bases as they were), one added once every file is (an override of a virtual function the edit
  // adds in another file). (Until 2026-12-15 each file's were followed at its own graft: a virtual function added to a base
  // and its override in a derived class's file grafted before the base's was "an override that overrides no virtual
  // function", a build from scratch, and so was one taken out with its override where the base's file came first.)
  for (FunctionChange& c : functionEdits)
    for (auto& [f, container] : c.removed)
      if (!followOverride(f, true))
      {
        logBuildNote("not incremental: " + kept.files[c.index].path.string() + ": " + why);
        return false;
      }
  for (FunctionChange& c : functionEdits)
  {
    rewalk.insert(c.index);
    wholeFiles.insert(c.index);
    std::vector<const Decl*> taken;
    // (one of a class: its class's list of member functions too, which methods(T) goes through. Until 2026-12-22 one added was
    // found by its name alone, so that `for constexpr (auto m : methods(Shape))` in a function the edit left kept the old
    // functions, silently: spec kpp/server_methods_list_follows_a_function_added.)
    // (a constructor, a destructor, a conversion or an operator of one: what chooses it goes through its class's members, and
    // codegen makes of them what the class's layout and the functions it writes for the class are)
    for (auto& [f, container] : c.removed)
    {
      names.push_back(global.changedNameOf(f));
      if (container && container->kind == NodeKind::ClassDecl)
        names.push_back(global.changedMethodsOf(container));
      if (container && container->kind == NodeKind::ClassDecl && isSpecialMember(f))
        kept.changedLayouts.push_back(container);
      gone.push_back(f);
      kept.removedFunctions.push_back(f);
      taken.push_back(f);
      // (what the evaluator ran it for, as an edited body's; the types its body declares go in codegen, as a replaced one's)
      if (f->body && std::find(constantBodies.begin(), constantBodies.end(), f) == constantBodies.end())
        constantBodies.push_back(f);
      forEachNode(f, [&](Node* n) { dropTypeOf(kept, n); });
    }
    for (auto& [f, container] : c.added)
      kept.addedFunctions.push_back(f);
    // A data member removed or changed: its name in its class, its declared type, its class's
    // member list (read by position) are what readers read.
    // (a static one, plainStaticMember: in no layout; --debug-info's type of its class lists it, made again with a
    // changed layout's)
    // (a static constant's value, which codegen's evaluations read where no walk named it: through a template's instance,
    // `B::size` of `Total<Yes, No>`, removedGlobals)
    for (auto& [v, cls] : c.removedMembers)
    {
      names.push_back(global.changedNameOf(v));
      gone.push_back(v);
      if (!(v->flags & DF_Static) || kept.options.debugInfo)
        kept.changedLayouts.push_back(cls);
      if (v->flags & DF_Static)
        kept.removedGlobals.push_back(v);
      taken.push_back(v);
      forEachNode(v, [&](Node* n) { dropTypeOf(kept, n); }); // (its unnamed class, those a lambda in its initializer declares)
    }
    // A variable of a namespace taken out: its name is what readers read (plainVariable: what the evaluator read of it, it
    // read by its name), its value what codegen's evaluations read. (Until 2026-12-23 only a constexpr one could go or come.)
    for (auto& [v, container] : c.removedVariables)
    {
      names.push_back(global.changedNameOf(v));
      gone.push_back(v);
      taken.push_back(v);
      kept.removedGlobals.push_back(v);
      forEachNode(v, [&](Node* n) { dropTypeOf(kept, n); });
    }
    // An alias taken out: its name is what readers read, its declared type what they read through it. A static_assert's walk
    // goes with it.
    for (auto& [d, container] : c.removedAside)
    {
      if (d->kind == NodeKind::UsingAliasDecl)
        names.push_back(global.changedNameOf(static_cast<const UsingAliasDecl*>(d)));
      gone.push_back(d);
      taken.push_back(d);
    }
    // A class, an enumeration or an explicit type taken out whole: its name and its declared type are what readers read (what names a
    // member reached the type first, or is an instance made for it, dropped when nothing asks for it). What it declares goes with it:
    // its functions as removed ones (a hidden friend too), what the evaluator ran of them found as an edited body's runs are, and the
    // types in it and in its functions, whose layouts, names and what code generation made for them (the functions of an enumeration's
    // names, E::values, a class's static members, a debug type) go as a dropped class instance's do.
    auto takeOutWhole = [&](Decl* type)
    {
      gone.push_back(type);
      taken.push_back(type);
      forEachMember(type, [&](Decl* m)
      {
        taken.push_back(m);
        if (m->kind != NodeKind::FunctionDecl)
        {
          if (m->kind != NodeKind::VariableDecl || (m->flags & DF_Static))
            gone.push_back(m);
          return;
        }
        auto* f = static_cast<FunctionDecl*>(m);
        if (m->builtin || ((f->flags & DF_Friend) && !f->body))
          return;
        if (f->body)
          constantBodies.push_back(f);
        if (f->templateParams.empty())
          kept.removedFunctions.push_back(f);
      });
      // (Until 2026-12-30 the types that its functions' bodies declare stayed: an enumeration in a member function given other
      // enumerators by the edit that gave its class a base, or taken out with the class and put back so, kept its functions, and
      // `mode.str()` gave the old names, silently: spec kpp/server_enumeration_in_a_function_of_a_class_put_in_anew_has_its_own_names)
      forEachNode(type, [&](Node* n) { dropTypeOf(kept, n); });
    };
    for (auto& [cls, container] : c.removedClasses)
    {
      names.push_back(global.changedNameOf(cls));
      takeOutWhole(cls);
    }
    for (auto& [e, container] : c.removedEnums)
    {
      names.push_back(global.changedNameOf(e));
      takeOutWhole(e);
    }
    // One put in: its functions as added ones, and a static member that a build from scratch may build at the program's start.
    auto putInWhole = [&](Decl* type)
    {
      forEachMember(type, [&](Decl* m)
      {
        if (m->builtin || !m->templateParams.empty())
          return;
        if (m->kind == NodeKind::FunctionDecl && !((m->flags & DF_Friend) && !static_cast<FunctionDecl*>(m)->body))
          kept.addedFunctions.push_back(static_cast<FunctionDecl*>(m));
        else if (m->kind == NodeKind::VariableDecl && (m->flags & DF_Static) && !(m->flags & DF_Constexpr))
          kept.addedGlobals.push_back(m);
      });
    };
    for (auto& [cls, container] : c.addedClasses)
      putInWhole(cls);
    for (auto& [e, container] : c.addedEnums)
      putInWhole(e);
    // An enumeration's enumerators edited (plainEnum: the enumeration kept, the enumerators after those kept as they were
    // taken out, the new ones put in after them): the ones taken out and put in are what readers named, its list what read
    // it by position (a switch that names them all, count, isValid() and enumerators(E) evaluated: enumeratorsRead), and
    // E::values' declared type, `E[count]`, what read that. Codegen runs in full: the switches on it, its generated members
    // (str(), fromStr() ...) and its debug type are made of its enumerators.
    for (const FunctionChange::EnumEdit& edit : c.enumEdits)
      for (EnumeratorDecl* en : edit.removed)
      {
        names.push_back(GlobalScope::ChangedName{en->name, nullptr});
        gone.push_back(en);
        taken.push_back(en);
      }
    if (!taken.empty())
    {
      std::vector<const void*> uses = global.instancesUsedBy(taken);
      std::vector<const void*>& into = removedUses[c.index];
      into.insert(into.end(), uses.begin(), uses.end());
      if (std::any_of(taken.begin(), taken.end(), [](const Decl* d) { return d->kind == NodeKind::FunctionDecl; }))
      {
        std::vector<const void*> made = global.instancesMadeOf(taken);
        madeOfTaken.insert(madeOfTaken.end(), made.begin(), made.end());
      }
    }
    // The copies of a taken-out variable's initializer that constant evaluation read (a data member's default initializer that
    // a constant's aggregate initialization ran: Walker's constInitializerOf) go with it, as an edited initializer's do: nothing
    // asks for them again (a member added in its place is another declaration), and they hold the tokens of the version they
    // were made from. Until 2026-12-14 they stayed: a data member whose type an edit changed (taken out and added again), then
    // taken out by the next edit, had the first version's copy mapped as a kept node, and that build was one from scratch ("a
    // kept node's token has no place in the new version"; the edit fuzzer, seed 131). So do those of a taken-out function's
    // default arguments (spec kpp/server_constructor_added_and_changed_is_incremental).
    // (And those of a taken-out enumerator's value, which an array's bound or a template's argument in a template read: until 2026-12-24
    // the second edit of the value was a build from scratch, spec kpp/server_enumerator_edited_again_that_a_template_reads_is_incremental.)
    std::vector<const Decl*> takenVariables;
    for (const Decl* d : taken)
      if (d->kind == NodeKind::VariableDecl || d->kind == NodeKind::EnumeratorDecl)
        takenVariables.push_back(d);
      else if (d->kind == NodeKind::FunctionDecl)
        for (const Decl* p : static_cast<const FunctionDecl*>(d)->params)
          takenVariables.push_back(p);
    if (!takenVariables.empty() && !global.takeOutInitializerCopies(takenVariables, why))
    {
      logBuildNote("not incremental: " + why);
      return false;
    }
    if (!graftFunctions(kept, c, why))
    {
      logBuildNote("not incremental: " + kept.files[c.index].path.string() + ": " + why);
      return false;
    }
  }
  if (!indexGrafted(kept, functionEdits, why))
  {
    logBuildNote("not incremental: " + why);
    return false;
  }
  {
    std::vector<NamespaceDecl*> blocks;
    for (const FunctionChange& c : functionEdits)
      for (auto& [ns, container] : c.removedNamespaces)
        blocks.push_back(ns);
    if (!blocks.empty() && !global.unindexNamespaces(blocks, kept.parsed, namespaceNames))
    {
      logBuildNote("not incremental: a namespace whose last block was taken out still holds a declaration, written outside it");
      return false;
    }
  }
  for (uint32_t symbol : namespaceNames)
    names.push_back(GlobalScope::ChangedName{symbol, nullptr});
  // What a parse checks across the program's files (runParse): an error there is a build from scratch's to say. (Until 2026-12-30 a
  // test's second one of its name in a suite, and an enumeration without the enumerator that a config:: constant's value names, said
  // something else in a compile server's build after the edit.)
  if (suitesEdited && !testSuiteErrors(kept).empty())
  {
    logBuildNote("not incremental: the program's test suites are in error after the edit");
    return false;
  }
  if (!now.configDeclared.empty())
  {
    std::set<std::string_view> ofConfig; // (the last names of the types that config:: constants have)
    for (const auto& [name, source] : now.configDeclared)
      if (source.declaration.kind == "enum")
        ofConfig.insert(std::string_view(source.declaration.type).substr(source.declaration.type.rfind(':') + 1));
    auto named = [&](const QualifiedName& name)
    {
      return !name.empty() && name.last().symbol != UINT32_MAX && ofConfig.count(kept.symbols->name(name.last().symbol)) != 0;
    };
    bool edited = false;
    for (const FunctionChange& c : functionEdits)
    {
      edited = edited || (!ofConfig.empty() && (!c.removedNamespaces.empty() || !c.addedNamespaces.empty()));
      for (const auto* list : {&c.removedEnums, &c.addedEnums})
        for (auto& [e, container] : *list)
          edited = edited || named(e->name);
      for (const auto* list : {&c.removedClasses, &c.addedClasses})
        for (auto& [cls, container] : *list)
        {
          edited = edited || named(cls->name);
          forEachMember(cls, [&](const Decl* m)
          {
            edited = edited || (m->kind == NodeKind::EnumDecl && named(static_cast<const EnumDecl*>(m)->name));
          });
        }
      for (const FunctionChange::EnumEdit& edit : c.enumEdits)
        edited = edited || named(edit.enumeration->name);
    }
    if (edited && !configEnumerationErrors(kept, now.configDeclared).empty())
    {
      logBuildNote("not incremental: the enumeration of a config:: constant is another after the edit, without the constant's enumerator");
      return false;
    }
  }
  for (FunctionChange& c : functionEdits)
  {
    // (once grafted: an added member's class is then the kept one, its lookups' scope)
    for (auto& [f, container] : c.added)
    {
      names.push_back(global.changedNameOf(f));
      if (container && container->kind == NodeKind::ClassDecl)
        names.push_back(global.changedMethodsOf(container));
      if (container && container->kind == NodeKind::ClassDecl && isSpecialMember(f))
        kept.changedLayouts.push_back(container);
    }
    for (auto& [v, cls] : c.addedMembers)
    {
      names.push_back(global.changedNameOf(v));
      if (!(v->flags & DF_Static) || kept.options.debugInfo)
        kept.changedLayouts.push_back(cls);
      if ((v->flags & (DF_Static | DF_Constexpr)) == DF_Static)
        kept.addedGlobals.push_back(v); // (one that a build from scratch may build at the program's start)
    }
    for (auto& [v, container] : c.addedVariables)
    {
      names.push_back(global.changedNameOf(v));
      if (!(v->flags & DF_Constexpr))
        kept.addedGlobals.push_back(v);
    }
    for (auto& [cls, container] : c.addedClasses)
      names.push_back(global.changedNameOf(cls));
    for (auto& [e, container] : c.addedEnums)
      names.push_back(global.changedNameOf(e));
    for (auto& [d, container] : c.addedAside)
      if (d->kind == NodeKind::UsingAliasDecl)
        names.push_back(global.changedNameOf(static_cast<const UsingAliasDecl*>(d)));
    // A kept member that has another access now: what names it is walked again, as that is where its access is checked. A data
    // member's is its class's too (an aggregate has no private one, a layout reuses no public class's tail padding), and so is
    // that of a constructor, a destructor, a conversion or an operator, which what chooses it finds in the class's member list.
    for (auto& [m, cls] : c.accessChanged)
    {
      if (global.isTemplateContext(cls))
      {
        logBuildNote("not incremental: " + kept.files[c.index].path.string() + ": the access of a member of a class template changed");
        return false;
      }
      auto named = [&](uint32_t symbol)
      {
        if (symbol != UINT32_MAX)
          names.push_back(global.changedMemberOf(cls, symbol));
      };
      switch (m->kind)
      {
        case NodeKind::UsingAliasDecl:
          names.push_back(global.changedNameOf(static_cast<const UsingAliasDecl*>(m)));
          global.forgetAliasNames();
          break;
        case NodeKind::VariableDecl:
          names.push_back(global.changedNameOf(static_cast<const VariableDecl*>(m)));
          if (!(m->flags & DF_Static) || kept.options.debugInfo)
            kept.changedLayouts.push_back(cls);
          break;
        case NodeKind::FunctionDecl:
          names.push_back(global.changedNameOf(static_cast<const FunctionDecl*>(m)));
          names.push_back(global.changedMethodsOf(cls));
          if (isSpecialMember(static_cast<const FunctionDecl*>(m)))
            kept.changedLayouts.push_back(cls);
          if (kept.codegen)
            describeAgain(*kept.codegen, cls);
          break;
        case NodeKind::ClassDecl:
          if (const auto* nested = static_cast<const ClassDecl*>(m); !nested->name.empty())
            named(nested->name.last().symbol);
          break;
        case NodeKind::EnumDecl: // (the enumerators of one that is no enum class are names of the class too)
          if (const auto* nested = static_cast<const EnumDecl*>(m); !nested->name.empty())
            named(nested->name.last().symbol);
          for (const Decl* en : static_cast<const EnumDecl*>(m)->enumerators)
            named(static_cast<const EnumeratorDecl*>(en)->name);
          break;
        case NodeKind::UsingNameDecl: // (what it brings in: a base's constructors or operators too)
          if (const QualifiedName& name = static_cast<const UsingNameDecl*>(m)->name; !name.empty())
          {
            named(name.last().symbol);
            if (name.last().special || (name.parts.size() > 1 && name.last().symbol == name.parts[name.parts.size() - 2].symbol))
              kept.changedLayouts.push_back(cls);
          }
          break;
        case NodeKind::StaticAssertDecl:
        case NodeKind::EmptyDecl:
        case NodeKind::FriendDecl:
        case NodeKind::UsingDirectiveDecl: break; // (nothing names one)
        default:
          logBuildNote("not incremental: " + kept.files[c.index].path.string() + ": the access of a member of a kind of its own changed");
          return false;
      }
    }
    for (const FunctionChange::EnumEdit& edit : c.enumEdits)
    {
      for (EnumeratorDecl* en : edit.added)
        names.push_back(GlobalScope::ChangedName{en->name, nullptr});
      global.forgetEnumerators(edit.enumeration);
      enumeratorsChanged(edit.enumeration, edit.added.size() != edit.removed.size());
    }
  }
  // (every file's names are indexed now, and nothing of the new text is typed yet)
  for (const ChangedFile& c : changed)
    global.decideCasts(*kept.parsed[c.index], c.casts);
  for (const FunctionChange& c : functionEdits)
    global.decideCasts(*kept.parsed[c.index], c.casts);
  for (FunctionChange& c : functionEdits)
    for (auto& [f, container] : c.added)
      if (!followOverride(f, false))
      {
        logBuildNote("not incremental: " + kept.files[c.index].path.string() + ": " + why);
        return false;
      }
  std::sort(kept.changedLayouts.begin(), kept.changedLayouts.end());
  kept.changedLayouts.erase(std::unique(kept.changedLayouts.begin(), kept.changedLayouts.end()), kept.changedLayouts.end());
  memberLists.insert(memberLists.end(), kept.changedLayouts.begin(), kept.changedLayouts.end());
  // Codegen takes changed layouts (rebuildLLVM lays them out again, or declines); it runs in full
  // for a lambda or a local type renumbered (remapKeptFile).
  if (kept.positionalCodegenInFull)
    inFull("a lambda or a local type was renumbered (its name is its number in the file)");
  if (carriedInFull)
    inFull("the last build generated no code and changed what codegen does not follow");
  // A function with a `for constexpr` in its body is emitted from a private copy (Emitter::emitFunction, privateInstance), which
  // codegen types again outside any unit, so the copy's walk is a unit of its own that reads what the function's does: the
  // function it copies (its first token, under the same parent) stands for it, emitted again as its own walk's readers are
  // (codegen copies it anew). Null when it is not found, which leaves codegen in full. (Until 2026-12-07 the copy was
  // emitted beside the function, both defined in one module: the game's EvolutionFactors(MapDeserialiser&), at an edit
  // of MapDeserialiser::load.)
  auto copiedFrom = [](const Decl* d) -> const Decl*
  {
    if (d->kind != NodeKind::FunctionDecl || !(d->attributes & ATTR_InstanceCopy))
      return d;
    Span<Decl*> siblings = !d->parent                                  ? (d->file ? d->file->decls : Span<Decl*>())
                           : d->parent->kind == NodeKind::ClassDecl     ? static_cast<const ClassDecl*>(d->parent)->members
                           : d->parent->kind == NodeKind::EnumDecl      ? static_cast<const EnumDecl*>(d->parent)->members
                           : d->parent->kind == NodeKind::NamespaceDecl ? static_cast<const NamespaceDecl*>(d->parent)->decls
                                                                        : Span<Decl*>();
    for (const Decl* s : siblings)
      if (s && s->kind == NodeKind::FunctionDecl && s->token == d->token && s->file == d->file && !(s->attributes & ATTR_InstanceCopy))
        return s;
    return nullptr;
  };
  // A declaration without a body whose walk read a change: its out-of-line definition is emitted again, a defaulted
  // function as its record says (rebuildLLVM), and a deleted or pure one has no code. (Until 2026-11-10 codegen in full: a
  // constructor's edit is read by every walk that names its class, the defaulted operators' among them; 7 of 83 game
  // files' one-token edits, and thread F's probe.) One whose definition is a template's (an explicit instantiation,
  // `template void IconDrawSpecification::drawIDWithQuality<SignalID>(...)`, whose parameter `Vector shift` reads Vector's
  // constructors): the template's instances codegen has are emitted again, as an instance that read a change has them
  // (instancesOf; rebuildLLVM's instanceOfEdited), and none it has not. (Until 2026-11-10 codegen in full: the template's
  // definition given as a changed body left one function more than a build from scratch has; Util/Vector.kpp's
  // constructor edit, F's probe: 4.7 to 5.1 s.) False: none of these, codegen runs in full.
  auto emittedAgain = [&](FunctionDecl* f)
  {
    Decl* def = global.definitionOf(f);
    if (def && def != f && def->kind == NodeKind::FunctionDecl && static_cast<FunctionDecl*>(def)->body && def->templateParams.empty() &&
        !global.isTemplateContext(def))
      kept.changedBodies.push_back(static_cast<FunctionDecl*>(def));
    else if (def && def != f && def->kind == NodeKind::FunctionDecl && static_cast<FunctionDecl*>(def)->body)
    {
      if (std::find(kept.instancesOf.begin(), kept.instancesOf.end(), def) == kept.instancesOf.end())
        kept.instancesOf.push_back(def);
    }
    else if (f->flags & DF_Default)
      kept.changedBodies.push_back(f);
    else if (def == f && !f->body && !(f->flags & DF_Friend) && f->parent && f->parent->kind == NodeKind::ClassDecl)
      ; // A member function declared and never defined (`Redirector& operator=(const Redirector&);`, declared to forbid it): no code.
    else if (!(f->flags & (DF_Delete | DF_Pure)))
      return false;
    return true;
  };
  // What a declaration's walk resolves that its callers' code is made from (a default argument, which a call that leaves
  // it out evaluates; whether it is noexcept, explicit, conditional or constrained), or a template's: codegen cannot tell
  // which code a change it read reaches. Not a literal default of a parameter of a built-in or pointer type (`bool force =
  // false`, `Point* offset = nullptr`, `i32 step = -1`): a constant, which no edit reaches.
  auto literalDefault = [](const ParamDecl* p)
  {
    const Expr* e = p->defaultValue;
    if (e && e->kind == NodeKind::UnaryExpr && !static_cast<const UnaryExpr*>(e)->isKeyword && !static_cast<const UnaryExpr*>(e)->postfix &&
        (static_cast<const UnaryExpr*>(e)->op == uint32_t(P::Minus) || static_cast<const UnaryExpr*>(e)->op == uint32_t(P::Plus)))
      e = static_cast<const UnaryExpr*>(e)->operand;
    const Type* t = p->type;
    while (t && t->kind == NodeKind::ConstType)
      t = static_cast<const ConstType*>(t)->inner;
    return e && e->kind == NodeKind::LiteralExpr && t && (t->kind == NodeKind::BuiltinType || t->kind == NodeKind::PointerType);
  };
  // A default argument whose value no edit reaches unless the walk of its declaration, done again, decides another name in it
  // or its parameter gets a type that converts it otherwise: a literal of a parameter whose type is a name (`Count tries = 32`
  // of `using Count = u32;`), or an enumerator (`Flush options = Flush::Async`). Compared once the walks are done
  // (defaultsStand).
  auto checkedDefault = [](const ParamDecl* p)
  {
    const Expr* e = p->defaultValue;
    if (e && e->kind == NodeKind::UnaryExpr && !static_cast<const UnaryExpr*>(e)->isKeyword && !static_cast<const UnaryExpr*>(e)->postfix &&
        (static_cast<const UnaryExpr*>(e)->op == uint32_t(P::Minus) || static_cast<const UnaryExpr*>(e)->op == uint32_t(P::Plus)))
      e = static_cast<const UnaryExpr*>(e)->operand;
    return e && (e->kind == NodeKind::LiteralExpr || e->kind == NodeKind::NameExpr);
  };
  auto resolvedForCallers = [&](FunctionDecl* f)
  {
    if (f->requiresClause || f->condition || f->explicitCondition || f->noexceptCondition || f->overrideCondition || !f->objectArgs.empty() ||
        !f->templateParams.empty() || global.isTemplateContext(f))
      return true;
    for (const Decl* p : f->params)
      if (p->kind == NodeKind::ParamDecl && static_cast<const ParamDecl*>(p)->defaultValue && !literalDefault(static_cast<const ParamDecl*>(p)) &&
          !checkedDefault(static_cast<const ParamDecl*>(p)))
        return true;
    return false;
  };
  // What the walk of f decided in each of its default arguments that are checked after the walks (checkedDefault), in its
  // parameters' order: none when it has no such default.
  auto checkedDecisions = [&](const FunctionDecl* f)
  {
    std::vector<std::vector<const void*>> decided;
    for (Decl* p : f->params)
      if (p->kind == NodeKind::ParamDecl && static_cast<ParamDecl*>(p)->defaultValue && !literalDefault(static_cast<ParamDecl*>(p)) &&
          checkedDefault(static_cast<ParamDecl*>(p)))
        decided.push_back(global.decisionsIn(static_cast<ParamDecl*>(p)->defaultValue));
    return decided;
  };
  // Whether f's checked default arguments are the constants they were, once its walk is done again: it decided the same in
  // each, the literal's parameter is of an arithmetic or pointer type, the enumerator's of an arithmetic or enumeration type,
  // and the enumerator's enumeration has values written as literals, or following on, up to it (a value computed by code
  // changes with an edit of that code's body; an edit of its enumerators up to it takes it out and puts a new one in, which
  // the walk decides). Its callers that leave it out hold the value, converted to the parameter's type: a new type of the
  // parameter is a new name of f (namesStand).
  auto defaultsStand = [&](FunctionDecl* f, const std::vector<std::vector<const void*>>& before)
  {
    auto strip = [](const Expr* e) -> const Expr*
    {
      if (e && e->kind == NodeKind::UnaryExpr && !static_cast<const UnaryExpr*>(e)->isKeyword && !static_cast<const UnaryExpr*>(e)->postfix &&
          (static_cast<const UnaryExpr*>(e)->op == uint32_t(P::Minus) || static_cast<const UnaryExpr*>(e)->op == uint32_t(P::Plus)))
        return static_cast<const UnaryExpr*>(e)->operand;
      return e;
    };
    const Ty* ft = global.typeOfDecl(f);
    size_t count = std::count_if(f->params.begin(), f->params.end(), [](const Decl* p) { return p->kind == NodeKind::ParamDecl; });
    if (!ft || ft->kind != TyKind::Function || ft->args.size() != count)
      return false;
    size_t arg = 0, checked = 0;
    for (Decl* d : f->params)
    {
      if (d->kind != NodeKind::ParamDecl)
        continue;
      auto* p = static_cast<ParamDecl*>(d);
      const Ty* t = ft->args[arg++];
      if (!p->defaultValue || literalDefault(p) || !checkedDefault(p))
        continue;
      if (checked >= before.size() || global.decisionsIn(p->defaultValue) != before[checked++])
        return false;
      bool arithmetic = t && (t->kind == TyKind::Bool || t->kind == TyKind::Char || t->kind == TyKind::Int || t->kind == TyKind::Float);
      const Expr* e = strip(p->defaultValue);
      if (e->kind == NodeKind::LiteralExpr)
      {
        if (!arithmetic && !(t && (t->kind == TyKind::Pointer || t->kind == TyKind::Nullptr)))
          return false;
        continue;
      }
      const Decl* named = static_cast<const NameExpr*>(e)->resolved;
      if (!named || named->kind != NodeKind::EnumeratorDecl || !named->parent || named->parent->kind != NodeKind::EnumDecl ||
          (!arithmetic && !(t && t->kind == TyKind::Enum)))
        return false;
      auto* enumeration = static_cast<const EnumDecl*>(named->parent);
      for (const Decl* x : enumeration->enumerators)
      {
        const Expr* value = x->kind == NodeKind::EnumeratorDecl ? strip(static_cast<const EnumeratorDecl*>(x)->value) : nullptr;
        if (value && value->kind != NodeKind::LiteralExpr)
          return false;
        if (x == named)
          break;
      }
    }
    return checked == before.size();
  };
  // The parameters of f, whose walk read a change, and of the lambdas and classes in it, whose default arguments the calls that leave
  // them out hold (Emitter::noteDefault).
  auto changedDefaults = [&](FunctionDecl* f)
  {
    auto give = [&](Node* n)
    {
      if (n->kind == NodeKind::ParamDecl && static_cast<ParamDecl*>(n)->defaultValue && !literalDefault(static_cast<ParamDecl*>(n)))
        kept.changedGlobals.push_back(static_cast<ParamDecl*>(n));
    };
    for (Decl* p : f->params)
      give(p);
    forEachDefinitionNode(f, give);
  };
  // What reads the edit is walked and checked again, in rounds. Where that decides something else which others have who read no change
  // themselves (an `auto` variable gets another type, a constant's initializer calls another overload, an instance deduces another return
  // type, a lambda holds something else: GlobalScope::DecidedAnew), a further round walks and checks again what has it, as if the edit had
  // changed it, until one decides nothing anew. A round is complete as the one round of most edits is, and what they change for code
  // generation adds up. (Until 2026-12-30 such a decision made the build one from scratch.)
  GlobalScope::DecidedAnew anew; // what the round before decided anew
  // The declarations without a body whose walks read a change and whose default arguments are compared after the walks
  // (checkedDefault), with what each walk decided in them before.
  std::vector<std::pair<FunctionDecl*, std::vector<std::vector<const void*>>>> checkedAfterWalks;
  const std::unordered_set<const Decl*> removedSet(gone.begin(), gone.end());
  // The function templates the edit took out (plainFunctionTemplate; one whose declaration changed is taken out and added): their
  // instances go, none checked again (what asked for one walks again, as it read the template's name, and asks for an instance of
  // what it finds now), and what they asked for goes once nothing asks for it (unasked).
  std::unordered_set<const Decl*> removedTemplates;
  for (FunctionChange& c : functionEdits)
  {
    for (auto& [f, container] : c.removed)
      if (!f->templateParams.empty())
        removedTemplates.insert(f);
    auto templatesIn = [&](const Decl* type) // (an enumeration's checkValid() too, which the parser declares in every one of kpp's)
    {
      forEachMember(type, [&](const Decl* m)
      {
        if (m->kind == NodeKind::FunctionDecl && !m->templateParams.empty())
          removedTemplates.insert(m);
      });
    };
    for (auto& [cls, container] : c.removedClasses)
      templatesIn(cls);
    for (auto& [e, container] : c.removedEnums)
      templatesIn(e);
  }
  std::vector<FunctionDecl*> alone; // (the functions walked again without their files: the first round's)
  std::vector<size_t> aloneFiles;
  std::map<size_t, std::vector<const void*>> before; // the files walked again, each with what its old walks asked for
  std::vector<std::vector<const void*>> aloneBefore;
  size_t droppedInstances = 0; // codegen's, taken out (codegen makes them anew)
  std::vector<const void*> unasked; // what the old checks asked for and no unit asks for now (taken out after the walks)
  GlobalScope::InstantiationStats made{};
  auto inFileOrder = [](const Decl* a, const Decl* b)
  {
    uint32_t fa = a->file ? a->file->index : UINT32_MAX, fb = b->file ? b->file->index : UINT32_MAX;
    return fa != fb ? fa < fb : a->token < b->token;
  };
  constexpr size_t maxRounds = 16; // (each follows a chain of such declarations by one: `auto a = b;` of an `auto b = c;`)
  size_t round = 1;
  for (;; ++round)
  {
    GlobalScope::Decisions decisions; // what the reading walks and instances decided before they are walked and checked again
    std::vector<const void*> readingNow; // (this round's of readingInstances)
    if (!names.empty() || !constantBodies.empty() || !anew.empty())
    {
      if (round == 1 && !global.audienceListsStand())
      {
        logBuildNote("not incremental: a function or a class that a list of an audience names was added or taken out (private(Inserter::update, "
                     "Belt), design.md 15)");
        return false;
      }
      std::vector<const ParsedFile*> readers;
      std::vector<const Decl*> readingWalks, retypedVariables;
      if (!global.invalidateReaders(names, gone, readers, &readingWalks, constantBodies, &why, &readingNow, &typedByWalk, memberLists,
                                    &retyped, &kept.readingLayouts, &retypedVariables, &anew))
      {
        logBuildNote("not incremental: " + why);
        return false;
      }
      // A variable whose declared type read a change is as one the edit wrote anew: a data member's class is laid out again (a static
      // one's too for --debug-info, whose type of the class lists it), the definition of another goes and is made anew.
      for (const Decl* v : retypedVariables)
      {
        const bool member = v->parent && v->parent->kind == NodeKind::ClassDecl, data = member && !(v->flags & DF_Static);
        if (data || (member && kept.options.debugInfo))
          kept.changedLayouts.push_back(v->parent);
        if (data)
          continue;
        kept.removedGlobals.push_back(v);
        kept.changedGlobals.push_back(v);
      }
      std::sort(kept.changedLayouts.begin(), kept.changedLayouts.end());
      kept.changedLayouts.erase(std::unique(kept.changedLayouts.begin(), kept.changedLayouts.end()), kept.changedLayouts.end());
      readingInstances.insert(readingInstances.end(), readingNow.begin(), readingNow.end());
      decisions = global.decisionsOf(readingWalks, readingNow, retypedVariables);
      for (const ParsedFile* p : readers)
        if (p && !p->isImported)
        {
          rewalk.insert(p->index);
          wholeFiles.insert(p->index);
        }
      // Their functions' code changes with what they read (a call bound to a new overload); a
      // global's initializer that read one is no function codegen can emit again on its own.
      for (const Decl* walk : readingWalks)
      {
        const Decl* d = copiedFrom(walk);
        if (!d)
        {
          inFull(initializerOf(walk) + " (codegen's copy of it) read a changed name");
          continue;
        }
        auto* f = d->kind == NodeKind::FunctionDecl ? const_cast<FunctionDecl*>(static_cast<const FunctionDecl*>(d)) : nullptr;
        if (removedSet.count(d))
          continue;
        // An edited enumeration's own walk, of its enumerators' values and its methods: what codegen makes of the values is made
        // again (changedEnums), and its methods are emitted again (editedEnumMethods), as they may compare with an enumerator whose value the edit
        // changed (`this == North` after an enumerator inserted before North). Until 2026-12-18 they were not, silently (the edit
        // fuzzer, seed 306: kpp/server_enumerator_read_by_a_method_of_its_enumeration_is_emitted_again).
        if (editedEnums.count(d))
        {
          for (Decl* m : static_cast<const EnumDecl*>(d)->members)
            if (m->kind == NodeKind::FunctionDecl && !m->builtin && static_cast<FunctionDecl*>(m)->body)
              editedEnumMethods.push_back(static_cast<FunctionDecl*>(m));
          continue;
        }
        if (d->kind == NodeKind::EnumDecl) // (another's: its values are compared once it is walked, decisionsStand)
          continue;
        if (f && f->body)
        {
          kept.changedBodies.push_back(f);
          changedDefaults(f);
        }
        else if (d->kind == NodeKind::VariableDecl && !(d->flags & DF_Typedef) && !isConcept(d))
          kept.changedGlobals.push_back(d); // (its constructor emitted again)
        else if (d->kind == NodeKind::ClassDecl || d->kind == NodeKind::VariableDecl || d->kind == NodeKind::UsingAliasDecl ||
                 d->kind == NodeKind::UsingNameDecl || d->kind == NodeKind::StaticAssertDecl || d->kind == NodeKind::EmptyDecl)
        {
          // No code holds what it read: a class's own checks (Walker.cpp, walkDecl), a typedef, a concept, an alias, a
          // using-declaration (the code naming what it brings in reads the name itself), a static_assert. Its file's walk
          // reports their errors again; a declared type it changed is followed (invalidateReaders), and a decision that a
          // concept's constraint check made is compared (decisionsStand). But a specialization's arguments are in the names of
          // its functions and static members (compared once the walks are done).
          if (d->kind == NodeKind::ClassDecl && (d->flags & DF_Specialization))
            specializationsReading.push_back(static_cast<const ClassDecl*>(d));
          continue;
        }
        // A declaration without a body has no code of its own: what its walk read is read again as its file is walked, its
        // definition emitted again (emittedAgain). (Until 2026-12-07 codegen in full: a member function's walk reads its
        // bases' member lists, the overrides' checks, so a data member added to a base, OpenTTD's Vehicle, made 70 such
        // declarations of the classes deriving from it each a reason, Train::ConsistChanged the first.)
        else if (!f || resolvedForCallers(f))
          inFull(initializerOf(d) + " read a changed name");
        else if (std::vector<std::vector<const void*>> decided = checkedDecisions(f); !decided.empty())
        {
          // (its default arguments compared once the walks are done, with what the first round's walk had decided)
          if (std::none_of(checkedAfterWalks.begin(), checkedAfterWalks.end(), [&](const auto& c) { return c.first == f; }))
            checkedAfterWalks.push_back({f, std::move(decided)});
        }
        else if (!emittedAgain(f))
          inFull(initializerOf(d) + " read a changed name");
      }
      if (round == 1)
      {
        // The index line counts the entries and scopes as the index has them now: what the functions and classes added and took
        // out (a class's scope, and its member functions' local types').
        kept.indexEntries += global.entryCount() - entriesBefore;
        kept.indexScopes += global.scopeCount() - scopesBefore;
        char line[256];
        snprintf(line, sizeof line, "index:   %.3f s  (+%.3f s for out-of-line class definitions): %zu scopes, %zu entries\n", kept.indexTime,
                 kept.finishTime, kept.indexScopes, kept.indexEntries);
        kept.indexLine = line;
        if (kept.options.convertDir.empty())
          kept.clashes = global.topLevelClashes(kept.options.threads);
      }
    }
    // No declaration added or taken out: the names declared twice are the ones they were, each at the line where its
    // declarations are now (a comment added in a struct or a function's body above them moves them). (Until 2026-12-14 they
    // were reported at the lines they had: kpp/server_name_declared_twice_is_reported_at_its_lines_after_an_edit_moves_them.)
    else if (kept.options.convertDir.empty() && !kept.clashes.empty())
      kept.clashes = global.topLevelClashes(kept.options.threads);
    // Walked again: what they read recorded anew, and nothing instantiated that a resolve from
    // scratch would count differently.
    // A file whose changes are function bodies alone, and nothing else read a change in it, walks those functions alone, each
    // from where its file's walk started it (its scope, its class, the template parameters around it: GlobalScope::walksAlone),
    // not every function of the file: an edit of one test of the game's TestInserter.kpp (2,872 lines, 100 tests) walks one.
    // The file's statistics stay the older walk's, which only the report prints: a quiet server (an editor's, a query's; a
    // server builds one set of arguments) prints none, and one that prints them walks the file whole.
    if (round == 1 && !statisticsRead())
      for (const ChangedFile& c : changed)
      {
        if (wholeFiles.count(c.index))
          continue;
        std::vector<FunctionDecl*> functions;
        bool eachAlone = true;
        for (size_t k : c.changed)
        {
          const Body& b = c.oldBodies[k];
          eachAlone = eachAlone && !b.v && b.f && global.walksAlone(b.f);
          functions.push_back(b.f);
        }
        if (!eachAlone)
          continue;
        rewalk.erase(c.index);
        aloneFiles.push_back(c.index);
        alone.insert(alone.end(), functions.begin(), functions.end());
      }
    std::vector<size_t> walked(rewalk.begin(), rewalk.end());
    if (const std::string error = global.errorOfNoUnit(); !error.empty())
    {
      logBuildNote("not incremental: the last build had an error that no walk reported: " + error);
      return false;
    }
    // A walk takes back the errors its units reported (forgetWalks) and reports what it finds; one
    // reported outside any unit (the index's) it cannot, and a file with one is not walked again here.
    for (size_t index : walked)
      if (const std::string& path = kept.parsed[index]->path; global.unitlessErrorIn(path))
      {
        logBuildNote("not incremental: " + path + " is walked again and has an error reported outside its walks");
        return false;
      }
    // A reading walk's declaration typed by that walk (decltype, auto), and a local class's member typed by its function's: its type
    // before, compared with what the walk gives now (changed, what read it is out of date: a further round). (Before what the walks gave the
    // locals is forgotten, of which such a member's type is made.)
    std::vector<const Ty*> typesBefore;
    for (const Decl* d : typedByWalk)
      typesBefore.push_back(global.typeOfDecl(const_cast<Decl*>(d)));
    for (size_t index : walked)
    {
      std::vector<const void*>& asked = before[index];
      const std::vector<const void*> uses = global.instancesWalksUse(*kept.parsed[index]);
      asked.insert(asked.end(), uses.begin(), uses.end());
      if (auto it = removedUses.find(index); round == 1 && it != removedUses.end())
        asked.insert(asked.end(), it->second.begin(), it->second.end());
      std::sort(asked.begin(), asked.end());
      asked.erase(std::unique(asked.begin(), asked.end()), asked.end());
      global.forgetWalks(*kept.parsed[index]);
    }
    const std::vector<FunctionDecl*> aloneNow = round == 1 ? alone : std::vector<FunctionDecl*>{};
    for (FunctionDecl* f : aloneNow)
    {
      aloneBefore.push_back(global.instancesWalkUses(f));
      global.forgetWalk(f);
    }
    const std::vector<FunctionDecl*> bodiesNow = round == 1 ? templateBodies : std::vector<FunctionDecl*>{};
    global.forgetTypesFromWalks(typedByWalk);
    global.giveTypesAgain(bodiesNow, readingNow);
    global.beginRewalk(round > 1);
    // What the index told by the declared types that the edit gives functions: a build from scratch where another is right now, or where
    // it says an error. (Until 2026-12-30 nothing asked again. `i32 Plain::size() const { ... }`, declared `Size size() const;`, was
    // built without a message once `using Size = i32;` was u32, and after an edit that exchanged two such aliases a definition stayed
    // static that was the other declaration's now, SILENT:
    // spec kpp/server_definition_outside_its_class_is_matched_by_the_types_an_edit_gives.)
    for (const auto& [f, before] : retyped)
      if (!before || global.typeOfDecl(const_cast<Decl*>(f)) != before)
        if (!global.matchesStand(static_cast<FunctionDecl*>(const_cast<Decl*>(f))))
        {
          logBuildNote("not incremental: the declared type of " + global.writtenName(const_cast<Decl*>(f)) +
                       " is another now, by which the index matched a definition or another declaration");
          return false;
        }
    // A template's changed body: its instances copied anew and checked again, their statistics
    // replacing theirs (the kept total is made again from every instance walk's own). Before the
    // walks: one that runs the function in the evaluator (a static_assert) runs the instance's copy,
    // which must be the new body's (after them, it ran the old one's and kept its answer).
    std::vector<const Decl*> instancesOfChecked;
    GlobalScope::DecidedAnew now;
    // So are the instances that read a change (invalidateReaders), for the same reason: the copy of a plain function that the
    // evaluator runs (constInstanceBody) is one, and a walk that runs the function (a static_assert, a constant) runs the copy as
    // it reads now. Until 2026-12-13 they were checked again after the walks: a struct moved below a constexpr function that
    // binds names to it (`auto [a, b] = s;`) had the old copy's binding typed with the struct taken out, and another file's
    // static_assert running the function was "a condition the compiler cannot evaluate yet", where a build from scratch built
    // (kpp/server_class_moved_below_a_function_a_static_assert_runs). All of them together: the new body of a template may run a
    // function that read a change and that its old one did not run.
    const bool rechecked = (bodiesNow.empty() && (round > 1 || removedTemplates.empty()) && readingNow.empty()) ||
                           global.recheckInstancesOf(bodiesNow, readingNow, why, &droppedInstances, &instancesOfChecked,
                                                     &kept.droppedClasses, &unasked, removedTemplates, &now);
    // The files walked again on the build's threads, as a build from scratch walks them (resolveAll): a walk's statistics are
    // its file's own, which the tasks it queued add to once every walk is done. (Until 2026-12-14 one file after another: the
    // game's edit that adds a data member to Inserter walks 9 files again, 0.52 s, now 0.19 s on 4 threads.)
    for (size_t index : walked)
    {
      ResolveStats& s = kept.stats[index];
      s = ResolveStats{};
      s.file = kept.parsed[index].get();
      s.collectWhy = kept.options.showWhy > 0;
    }
    std::vector<ResolveStats> aloneStats(aloneNow.size()); // (printed by no one: the file's stay the older walk's)
    global.resolveAll(walked.size() + aloneNow.size(), kept.options.threads, [&](size_t n)
    {
      if (n >= walked.size())
        return global.resolveFunction(aloneNow[n - walked.size()], aloneStats[n - walked.size()]);
      size_t index = walked[n];
      global.resolveFile(*kept.parsed[index], kept.lexed[index].tokens, kept.files[index].text, kept.stats[index]);
    });
    {
      std::set<const Decl*> seen(kept.instancesOf.begin(), kept.instancesOf.end());
      for (const Decl* d : instancesOfChecked)
        if (seen.insert(d).second)
          kept.instancesOf.push_back(d);
      std::stable_sort(kept.instancesOf.begin(), kept.instancesOf.end(), inFileOrder);
    }
    // Codegen emits again the functions given, those that inlined one of them, the instances of a
    // changed template body, and every instance of a template one of whose instances read a change
    // (instancesOf: those checked again and those taken out, which it makes anew) (rebuildLLVM).
    std::string rewalkWhy;
    std::vector<const Decl*> instancesOfAsked; // (those that codegen had typed for itself and the walks asked for)
    const bool walkedSame = global.endRewalk(rewalkWhy, instancesOfAsked, kept.droppedClasses, now);
    for (const Decl* d : instancesOfAsked)
      if (std::find(kept.instancesOf.begin(), kept.instancesOf.end(), d) == kept.instancesOf.end())
        kept.instancesOf.push_back(d);
    std::stable_sort(kept.instancesOf.begin(), kept.instancesOf.end(), inFileOrder);
    if (!walkedSame || !rechecked)
    {
      logBuildNote("not incremental: " + (walkedSame ? why : rewalkWhy));
      return false;
    }
    const GlobalScope::InstantiationStats madeNow = global.rewalkCounts();
    made.classes += madeNow.classes;
    made.functions += madeNow.functions;
    made.bodies += madeNow.bodies;
    // What a walk or an instance's check decided otherwise than before that others have who read no change: the types that walks give, and the
    // decisions that a declared type or the evaluator's run read without a lookup of their own (GlobalScope::Decisions).
    global.typesStand(typedByWalk, typesBefore, now);
    if (!global.decisionsStand(decisions, now, why))
    {
      logBuildNote("not incremental: " + why);
      return false;
    }
    if (now.empty())
      break;
    if (round == maxRounds)
    {
      logBuildNote("not incremental: " + now.why + ", after " + std::to_string(round) + " rounds of walks");
      return false;
    }
    logBuildNote("incremental: a further round of walks: " + now.why);
    anew = std::move(now);
    names.clear();
    gone.clear();
    constantBodies.clear();
    memberLists.clear();
    typedByWalk.clear();
    rewalk.clear();
    wholeFiles.clear();
    for (const Decl* en : anew.enumerators)
    {
      names.push_back(GlobalScope::ChangedName{static_cast<const EnumeratorDecl*>(en)->name, nullptr});
      if (std::find(memberLists.begin(), memberLists.end(), en->parent) == memberLists.end())
        enumeratorsChanged(static_cast<EnumDecl*>(en->parent), false);
    }
  }
  // (a variable that the edit itself put in is made as that, whichever round walked it again, and each once)
  {
    const std::unordered_set<const Decl*> added(kept.addedGlobals.begin(), kept.addedGlobals.end());
    for (std::vector<const Decl*>* list : {&kept.changedGlobals, &kept.removedGlobals})
    {
      std::unordered_set<const Decl*> seen;
      std::erase_if(*list, [&](const Decl* d) { return round > 1 && (added.count(d) != 0 || !seen.insert(d).second); });
    }
  }
  bool same = true;
  if (!templateBodies.empty() || !readingInstances.empty())
    kept.instanceStats = global.instanceStatsAtResolveEnd();
  // What the old walks asked for and no one asks for now (an old lambda's closure in a template's
  // instance): taken out, as a build from scratch never makes it; the instances the rewalk made
  // counted in. The report's counts and the instances' statistics follow.
  // So are the instances that the old checks of the instances checked again asked for, and that no unit asked for before the
  // walks: those the walks asked for now aside, what no walk reaches goes, with what only it asked for (an instance of a
  // template body the edit took back from calling another template: `twiceOf<i32>`, and the `addOne<i32>` it called). One
  // call takes them all out, as each goes over every unit's recorded uses (until 2026-12-14 one for each file walked again:
  // the game's edit that adds a data member to Inserter walks 9 files again, and its resolve took 2.46 s, now 1.93 s).
  GlobalScope::InstantiationStats droppedCounts{};
  std::vector<const Decl*> droppedTemplates;
  std::sort(unasked.begin(), unasked.end());
  unasked.erase(std::unique(unasked.begin(), unasked.end()), unasked.end());
  std::vector<const void*> staleUses;
  std::vector<const ParsedFile*> walkedFiles;
  for (const auto& [index, asked] : before)
  {
    const ParsedFile& file = *kept.parsed[index];
    std::vector<const void*> after = global.instancesWalksUse(file), left;
    std::set_difference(asked.begin(), asked.end(), after.begin(), after.end(), std::back_inserter(staleUses));
    walkedFiles.push_back(&file); // (its declarations' typing too)
    std::set_difference(unasked.begin(), unasked.end(), after.begin(), after.end(), std::back_inserter(left));
    unasked = std::move(left);
  }
  for (size_t n = 0; n < alone.size(); ++n)
  {
    std::vector<const void*> after = global.instancesWalkUses(alone[n]), left;
    std::set_difference(aloneBefore[n].begin(), aloneBefore[n].end(), after.begin(), after.end(), std::back_inserter(staleUses));
    std::set_difference(unasked.begin(), unasked.end(), after.begin(), after.end(), std::back_inserter(left));
    unasked = std::move(left);
  }
  for (size_t index : aloneFiles)
    if (!before.count(index))
      walkedFiles.push_back(kept.parsed[index].get()); // (the typing of its functions' locals: those of an old body go)
  staleUses.insert(staleUses.end(), unasked.begin(), unasked.end());
  staleUses.insert(staleUses.end(), madeOfTaken.begin(), madeOfTaken.end());
  global.dropUnusedInstances(staleUses, walkedFiles, kept.closureInstancesGone, droppedCounts, droppedTemplates,
                             kept.droppedClasses, madeOfTaken, kept.oldCopies);
  // (what it took out and the askers it followed back to find what is still asked for: a few for an edit of one
  // function, where until 2026-12-19 every unit's requests were followed from every walk, 0.5 to 0.65 s of an edit of a
  // game test on 4 threads)
  if (auto [taken, askers] = global.lastDrop(); taken || askers)
    logBuildNote("incremental: " + std::to_string(taken) + " instance(s) no one asks for taken out, " + std::to_string(askers) +
                 " asker(s) looked at");
  if (made.classes || made.functions || made.bodies || !droppedTemplates.empty())
  {
    kept.instantiation.classes += made.classes - droppedCounts.classes;
    kept.instantiation.functions += made.functions - droppedCounts.functions;
    kept.instantiation.bodies += made.bodies - droppedCounts.bodies;
    kept.instanceStats = global.instanceStatsAtResolveEnd();
    // (codegen drops what it emitted for the old closures itself, rebuildLLVM: not every instance of their templates)
  }
  // A statistic's place in a replaced body (graftBodies) that no check again replaced.
  if (global.instanceStatsPlaceLost(kept.instanceStats))
  {
    same = false;
    why = "an instance's statistic names a place in a replaced body";
  }
  // An error's or a warning's place in a replaced body, or a place its message names that the edit replaced, that no unit done
  // again reported anew (remapKeptFile).
  if (same && global.checkerPlaceLost())
  {
    same = false;
    why = "a kept error or warning is at, or names, a place the edit replaced";
  }
  if (!same)
  {
    logBuildNote("not incremental: " + why);
    return false;
  }
  // A function whose declared type is another now: codegen names it by its type, so it (or an instance of it) may have another
  // name now: its code goes under the old one and is emitted under the new one (rebuildLLVM). The resolver followed the change
  // (the walks that read its declared type are done again), and a new result type alone keeps the name: what codegen emits again
  // of the function and its callers has it. A virtual function's name is in its class's tables, and those of the classes derived
  // from it: codegen in full. (Until 2026-12-30 every such function made it run in full, `using Level = explicit u8;` put in for
  // `using Level = u8;`, which `void set(Level level)` names. Until 2026-12-08 the function's definition and its callers were
  // emitted again, codegen keeping the names: a class added nearer than the typedef a parameter's type names,
  // `std::String describe(Count tries) const;` and logs::Count, made the server's program call the old function with the new
  // argument, silently printing a pointer's bits.)
  {
    std::vector<const Decl*> retypedNow; // (one whose type is not kept, Decl::cachedType, compared by its names too)
    for (const auto& [f, before] : retyped)
      if (!before || global.typeOfDecl(const_cast<Decl*>(f)) != before)
        retypedNow.push_back(f);
    for (const Decl* f : retypedNow)
      if (const Decl* cls = kept.codegen ? global.owningClass(const_cast<Decl*>(f)) : nullptr)
        describeAgain(*kept.codegen, cls);
    // (a function template's names say which of its name it is of where another of them may have the same instance: those of the
    // others beside one that the edit gave another type, added or took out)
    std::vector<const Decl*> beside;
    auto namedBeside = [&](const Decl* d)
    {
      auto* f = d->kind == NodeKind::FunctionDecl ? static_cast<FunctionDecl*>(const_cast<Decl*>(d)) : nullptr;
      if (f && !f->templateParams.empty())
        for (FunctionDecl* g : global.templatesBeside(f))
          beside.push_back(g);
    };
    std::for_each(retypedNow.begin(), retypedNow.end(), namedBeside);
    std::for_each(kept.addedFunctions.begin(), kept.addedFunctions.end(), namedBeside);
    std::for_each(kept.removedFunctions.begin(), kept.removedFunctions.end(), namedBeside);
    retypedNow.insert(retypedNow.end(), beside.begin(), beside.end());
    if (codegenCanFollow && kept.codegen && !retypedNow.empty())
      kept.renamedFunctions = renamedFunctions(*kept.codegen, retypedNow);
    for (FunctionDecl* f : kept.renamedFunctions)
      if (f->flags & (DF_Virtual | DF_Override))
        inFull("the virtual function " + global.writtenName(f) + " has another declared type, by which the tables of its class name it");
  }
  // A class template's specialization that an edited alias makes one for other arguments: codegen's names of its functions and static
  // members are those of another instance now. (Until 2026-12-29 they stayed: `template<> struct Row<Given>`'s size() was still
  // `Row<int32>::size` once `using Given = i32;` was u32, a second function of that name beside the one that Row<i32> has from the
  // template now, and the link refused the program: spec kpp/server_specialization_is_named_by_the_arguments_an_edit_gives_it.)
  for (const ClassDecl* spec : specializationsReading)
    if (codegenCanFollow && kept.codegen && !specialisationStands(*kept.codegen, spec))
      inFull("the specialization " + global.writtenName(const_cast<ClassDecl*>(spec)) + " is for other arguments now");
  // The declarations whose default arguments are compared now that their walks are done (checkedDefault): unless each is the
  // constant it was, codegen runs in full, as for any other default (its callers that leave it out hold it).
  if (!checkedAfterWalks.empty())
  {
    size_t instancesBefore = kept.instancesOf.size();
    for (const auto& [f, before] : checkedAfterWalks)
      if (!defaultsStand(f, before) || !emittedAgain(f))
        inFull(initializerOf(f) + " read a changed name");
    if (kept.instancesOf.size() != instancesBefore)
      std::stable_sort(kept.instancesOf.begin(), kept.instancesOf.end(), inFileOrder);
  }
  // What the edit may have changed that is asked of the whole program: a declaration changed, added or removed, a name read anew, a body the
  // evaluator may have run (a constexpr one, a template's, one with a copy in an instance record), a layout, an instance checked
  // again, a declaration typed by its walk. A plain function's body edit changes none, nor do the instances that no walk asks for now
  // (dropUnusedInstances: those made for a closure of the edited body, `updateUntil<lambda>` of a game test's edit, every one).
  const bool declarationsSame = round == 1 && functionEdits.empty() && names.empty() && constantBodies.empty() && templateBodies.empty() &&
                                readingInstances.empty() && kept.changedLayouts.empty() && kept.readingLayouts.empty() && !droppedInstances &&
                                typedByWalk.empty() && kept.instancesOf.empty();
  // The class instances' static_asserts and overrides checked by the builds before (GlobalScope::checkInstanceStaticAsserts) keep
  // their answers, but for those whose checks read what the edit changed; the class instances that the edit's walks made anew (of its new
  // closures) are new types, made since, and are checked, though their names are the old ones' (`Box<__lambda_1a806dfe_0>`).
  // (kovarex, 2026-11-18: every language-server check checked all of the game's again, 0.15 s. Until 2026-12-30 an edit of a declaration did.)
  global.forgetInstanceChecks();
  kept.instancesCheckedBefore = global.instancesChecked();
  // (what the driver keeps of the declarations: Build::entries, Build::debugValues)
  if (!declarationsSame)
    kept.entries.reset();
  if (!declarationsSame ||
      std::any_of(kept.replacedBodies.begin(), kept.replacedBodies.end(), [&](const FunctionDecl* f) { return kept.debugValues.bodies.count(f) != 0; }))
    kept.debugValues.right = false;
  if (const std::string instance = global.undecidedInstanceError(!declarationsSame); !instance.empty())
  {
    logBuildNote("not incremental: the check of " + instance + " finds an error, and its last use may be gone");
    return false;
  }
  // So does the unused-field report, unless a walk named other fields, or it reported one (GlobalScope::unusedFieldsStand), or the
  // edit dropped an instance (whose copy of a body named fields).
  if (!declarationsSame || !droppedTemplates.empty() || !global.unusedFieldsStand())
    global.reportUnusedFields(kept.parsed); // (the walked files' units named the fields anew, the others' as before)
  if (!declarationsSame)
    global.checkDeclarationConditions(kept.parsed);
  kept.resolveTime = seconds(Clock::now() - start);
  // The files this build edited, a debug build's pieces of their own (runCodegen); and those that left the program, empty now, go.
  kept.editedFiles.clear();
  auto wasEdited = [&](size_t k)
  {
    if (places[k].now != noFile)
      kept.editedFiles.push_back(kept.parsed[k]->path);
  };
  for (const ChangedFile& c : changed)
    wasEdited(c.index);
  for (const FunctionChange& c : functionEdits)
    wasEdited(c.index);
  if (left)
  {
    std::vector<uint8_t> gone;
    for (size_t k = 0; k < sources + joined; ++k)
      gone.push_back(places[k].now == noFile);
    static const std::vector<Token> none = []
    {
      SymbolTable names;
      return lex(std::string(), names).tokens;
    }();
    for (std::unique_ptr<ParsedFile>& file : takeFilesOut(kept, gone))
    {
      kept.global->unindexFile(*file);
      file->tokens = &none;
      file->text = {};
      kept.grafts.push_back(std::move(file)); // (its declarations are gone, but what the kept program made for them may name it)
    }
  }
  // The reports a build from scratch prints. The lexer's counts come from lexing every file again
  // into a table of its own (the kept table holds the old texts' identifiers too); with --quiet
  // there is no report, and nothing is lexed again (an editor's check, kpp --lsp).
  start = Clock::now();
  if (!quietOutput)
  {
    SymbolTable fresh;
    std::vector<LexResult> relexed(kept.files.size());
    parallelFor(kept.files.size(), kept.options.threads, [&](size_t i)
    {
      if (!kept.parsed[i]->isImported)
        relexed[i] = lex(kept.files[i].text, fresh);
    });
    double lexTime = seconds(Clock::now() - start);
    FileStats total;
    for (size_t i = 0; i < kept.files.size(); ++i)
      if (!kept.parsed[i]->isImported)
      {
        total.bytes += kept.files[i].text.size();
        total.tokens += relexed[i].tokens.size();
        total.lines += relexed[i].lineCount;
        total.errors += relexed[i].errorCount;
      }
    reportLex(files.size(), total, fresh.size(), kept.options.threads, collectTime, lexTime);
  }
  double lexTime = seconds(Clock::now() - start);
  report("%s", kept.importsLine.c_str());
  reportParse(kept, parseTime);
  report("%s", kept.indexLine.c_str());
  for (const std::string& clash : kept.clashes)
  {
    fprintf(stderr, "%s\n", clash.c_str());
    codegenExit = 1;
  }
  logBuildNote("incremental: " + std::to_string(changed.size() + functionEdits.size()) + " file(s) changed (" + std::to_string(functionEdits.size()) + " with whole functions), " +
               (joined ? std::to_string(joined) + " file(s) joined the program, " : std::string()) + (left ? std::to_string(left) + " file(s) left it, " : std::string()) + std::to_string(before.size()) + " file(s) walked again" +
               (alone.empty() ? std::string() : ", " + std::to_string(alone.size()) + " function(s) walked again without their files") +
               (readingInstances.empty() ? std::string() : ", " + std::to_string(readingInstances.size()) + " instance(s) that read a change checked again") +
               (droppedInstances ? " (" + std::to_string(droppedInstances) + " made by codegen dropped, to be made anew)" : std::string()) +
               (kept.renamedFunctions.empty() ? std::string() : ", " + std::to_string(kept.renamedFunctions.size()) + " function(s) of another declared type") +
               (kept.changedLayouts.empty() ? std::string() : ", " + std::to_string(kept.changedLayouts.size()) + " class layout(s) changed") +
               (kept.readingLayouts.empty() ? std::string() : ", " + std::to_string(kept.readingLayouts.size()) + " instance layout(s) that read a change"));
  {
    // (the server's own part of the build's time, which the report's lines, a build from scratch's, do not show)
    char times[160];
    snprintf(times, sizeof times, "incremental: read the sources %.3f s, parse the changes %.3f s, walks and checks again %.3f s, lexed again for the report %.3f s",
             collectTime, parseTime, kept.resolveTime, lexTime);
    logBuildNote(times);
  }
  // Codegen follows through its kept session when every module's object is where the last build
  // left it (an unchanged module is not assembled again, so it has no text to compile now).
  // The functions whose walks read an edited function's name are emitted again with it: an edit
  // that makes the function trivial makes its callers inline it (codegen's record knows only the
  // callers that inline it already).
  {
    std::vector<GlobalScope::ChangedName> edited;
    for (FunctionDecl* f : kept.changedBodies)
      edited.push_back(global.changedNameOf(f));
    auto readEdited = [&](const Decl* walk)
    {
      const Decl* d = copiedFrom(walk);
      if (!d)
        inFull(initializerOf(walk) + " (codegen's copy of it) read an edited function");
      else if (d->kind == NodeKind::FunctionDecl && static_cast<const FunctionDecl*>(d)->body)
      {
        kept.changedBodies.push_back(const_cast<FunctionDecl*>(static_cast<const FunctionDecl*>(d)));
        changedDefaults(const_cast<FunctionDecl*>(static_cast<const FunctionDecl*>(d)));
      }
      else if (d->kind == NodeKind::FunctionDecl)
      {
        if (!emittedAgain(const_cast<FunctionDecl*>(static_cast<const FunctionDecl*>(d)))) // (a declaration without a body)
          inFull(initializerOf(d) + " read an edited function");
      }
      else if (d->kind == NodeKind::VariableDecl && !(d->flags & DF_Typedef) && !isConcept(d))
        kept.changedGlobals.push_back(d); // (its constructor emitted again)
      else if (d->kind == NodeKind::UsingAliasDecl || d->kind == NodeKind::UsingNameDecl || d->kind == NodeKind::StaticAssertDecl ||
               d->kind == NodeKind::UsingDirectiveDecl || d->kind == NodeKind::DeductionGuideDecl || d->kind == NodeKind::EmptyDecl ||
               d->kind == NodeKind::ClassDecl || d->kind == NodeKind::VariableDecl ||
               (d->kind == NodeKind::EnumDecl && !global.isTemplateContext(const_cast<Decl*>(d))))
      {
        // No code holds what it read: an alias or a typedef, a concept (stdlib's ranges::SizedRange names `size`, so until
        // 2026-12-12 an edit of a function so named was codegen in full), a using-declaration (an inherited constructor's code
        // is its callers'), a static_assert (checked again by its walk), a class's own checks (its errors). A type it gives that ran
        // the edited body is a build from scratch already ("a declared type ran a changed body"). Until 2026-11-10 codegen in
        // full: a constructor's name is its class's, which `using super = Base;` names (20 of the game's classes for
        // FloatingGuiWindow's), 3 of 83 one-token edits of the game. Nor for an enumeration's values (`Front = start()`): whether an
        // edited body gives them others, invalidateReaders looks after; until 2026-12-24 codegen in full.
      }
      else
        inFull(initializerOf(d) + " read an edited function");
    };
    // (An instance whose code holds an edited body, inlined or constant-folded, codegen finds itself:
    // its inlined-body record, cef267b.)
    for (const Decl* d : global.walksReading(edited))
      readEdited(d);
  }
  // (and what the last build changed that generated no code: none of it removed since, as a removal
  // there makes codegen run in full)
  {
    std::unordered_set<const FunctionDecl*> removed(kept.removedFunctions.begin(), kept.removedFunctions.end());
    for (FunctionDecl* f : carriedBodies)
      if (!removed.count(f))
        kept.changedBodies.push_back(f);
    if (behind)
      kept.lineMaps.clear(); // (the kept objects' lines moved twice: compiled)
    for (MovedPositions& m : carriedPositions)
      kept.movedPositions.push_back(std::move(m));
    if (behind)
      for (MovedPositions& m : kept.movedPositions)
        m.all = true; // (the kept code's positions are older than either edit: every one of these files' moved)
    for (FunctionDecl* f : carriedMovedLines)
      if (!removed.count(f))
        kept.movedLines.push_back(f);
    for (FunctionDecl* f : carriedReplaced)
      if (!removed.count(f))
        kept.replacedBodies.push_back(f);
    kept.replacedLambdas.insert(kept.replacedLambdas.end(), carriedLambdas.begin(), carriedLambdas.end());
    for (const Decl* d : carriedGlobals)
      if (std::find(kept.changedGlobals.begin(), kept.changedGlobals.end(), d) == kept.changedGlobals.end())
        kept.changedGlobals.push_back(d);
    // (not a class instance that this build made again: a build that stopped before codegen, at a parse error in main, took out
    // the instance only main had asked for, `Box<i32>`, and its member functions with it, of which codegen kept the definitions;
    // the error fixed, main asks for it again, and the instance made again is the one codegen kept, its layout, name and debug
    // definition as they were. Until 2026-12-13 codegen took it for gone: its layout went and was laid out again by main, but its
    // debug definition, which the kept member functions name and no emission named again, went from its home module, where a
    // build from scratch defines it (--verify-incremental: "what it wrote differs" with --debug-info;
    // kpp/server_class_instance_used_again_after_a_parse_error_keeps_its_debug_definition))
    for (const Ty* t : carriedDropped)
      if (!global.hasClassInstance(t))
        kept.droppedClasses.push_back(t);
  }
  {
    // (not one taken out by this edit too: an override of an override taken out with it)
    std::unordered_set<const FunctionDecl*> removed(kept.removedFunctions.begin(), kept.removedFunctions.end());
    for (FunctionDecl* f : overriddenBodies)
      if (!removed.count(f))
        kept.changedBodies.push_back(f);
    for (FunctionDecl* f : editedEnumMethods)
      if (!removed.count(f))
        kept.changedBodies.push_back(f);
  }
  std::sort(kept.changedBodies.begin(), kept.changedBodies.end());
  kept.changedBodies.erase(std::unique(kept.changedBodies.begin(), kept.changedBodies.end()), kept.changedBodies.end());
  // An added function is emitted as added, never as a changed one too (its walk may read an edited
  // name: an overload that calls the function it overloads; codegen then emitted it twice).
  {
    std::unordered_set<const FunctionDecl*> added(kept.addedFunctions.begin(), kept.addedFunctions.end());
    std::erase_if(kept.changedBodies, [&](FunctionDecl* f) { return added.count(f) != 0; });
  }
  if (codegenCanFollow)
  {
    // (on a few threads: 264 pieces' objects and their hashes, a millisecond on one)
    std::vector<std::string> gone(kept.moduleBytes.size());
    parallelFor(gone.size(), std::min(8u, std::max(1u, kept.options.threads)), [&](size_t k) { gone[k] = objectGone(kept, k); });
    if (auto first = std::find_if(gone.begin(), gone.end(), [](const std::string& why) { return !why.empty(); }); first != gone.end())
      inFull(std::move(*first));
  }
  kept.rebuildCodegen = codegenCanFollow && kept.codegen && (!kept.options.exe.empty() || kept.options.check);
  if (!kept.rebuildCodegen)
    logBuildNote(std::string("codegen in full: ") + (!kept.codegen ? "no kept session" : !codegenCanFollow ? codegenInFullBecause + (codegenInFullOthers ? " (and " + std::to_string(codegenInFullOthers) + " more)" : std::string()) : "no executable"));
  noteIncrementalBuild(changed.empty() && functionEdits.empty() && !joined && !left);
  reportResolve(kept);
  kept.retiredCodegen.reset(); // (the client has its answer: reportResolve ends with buildDone)
  kept.global->releaseAnswers();
  return true;
}
}
